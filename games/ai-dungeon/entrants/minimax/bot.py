"""Dungeon squad program (one file, shared by the avatar and every robot).

What the squad remembers (in `team["st"]`): the map it has seen, the last
position of every enemy, the chargers it knows.  Every unit folds its own
copy of the observation into that shared state, so the plan survives a unit
that errors out.
"""
from array import array
from collections import deque

WALL = 1
FLOOR = 2
CHARGER = 3

# Per-turn scratch space (distance fields).  It is rebuilt from the map every
# turn, so it stays out of `team`: the team snapshot stays small and cheap to
# pickle.
_SCRATCH = {}


# ---------------------------------------------------------------- map helpers


def _new_map(w, h):
    stride = w + 2
    mp = bytearray((h + 2) * stride)
    for x in range(stride):
        mp[x] = WALL
        mp[(h + 1) * stride + x] = WALL
    for y in range(h + 2):
        mp[y * stride] = WALL
        mp[y * stride + stride - 1] = WALL
    return stride, mp


def _bfs(mp, stride, sources):
    """Walk distance from the nearest of `sources` (-1 where unreachable)."""
    field = array("i", [-1]) * len(mp)
    queue = deque()
    push = queue.append
    pop = queue.popleft
    for c in sources:
        if mp[c] != WALL and field[c] < 0:
            field[c] = 0
            push(c)
    while queue:
        c = pop()
        d = field[c] + 1
        n = c - 1
        if field[n] < 0 and mp[n] != WALL:
            field[n] = d
            push(n)
        n = c + 1
        if field[n] < 0 and mp[n] != WALL:
            field[n] = d
            push(n)
        n = c - stride
        if field[n] < 0 and mp[n] != WALL:
            field[n] = d
            push(n)
        n = c + stride
        if field[n] < 0 and mp[n] != WALL:
            field[n] = d
            push(n)
    return field


def _los(mp, stride, x0, y0, x1, y1):
    """Line of sight over the known map (walls block; a ray through a corner
    between two walls is blocked too).  Unknown cells count as open."""
    if x0 == x1 and y0 == y1:
        return True
    dx = x1 - x0
    dy = y1 - y0
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    adx = abs(dx)
    ady = abs(dy)
    nx = 0.5 / adx if adx else 1e18
    ny = 0.5 / ady if ady else 1e18
    sx_step = 1.0 / adx if adx else 0.0
    sy_step = 1.0 / ady if ady else 0.0
    x, y = x0, y0
    while x != x1 or y != y1:
        if ny < nx - 1e-12:
            y += sy
            ny += sy_step
        elif nx < ny - 1e-12:
            x += sx
            nx += sx_step
        else:
            if mp[(y + 1) * stride + (x + 1 + sx)] == WALL:
                return False
            if mp[(y + 1 + sy) * stride + (x + 1)] == WALL:
                return False
            x += sx
            y += sy
            nx += sx_step
            ny += sy_step
        if (x != x1 or y != y1) and mp[(y + 1) * stride + (x + 1)] == WALL:
            return False
    return True


def _ray_cells(x0, y0, x1, y1):
    """The cells a dash's path steps through (the start left out, the target
    last)."""
    cells = []
    dx = x1 - x0
    dy = y1 - y0
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    adx = abs(dx)
    ady = abs(dy)
    nx = 0.5 / adx if adx else 1e18
    ny = 0.5 / ady if ady else 1e18
    sx_step = 1.0 / adx if adx else 0.0
    sy_step = 1.0 / ady if ady else 0.0
    x, y = x0, y0
    while x != x1 or y != y1:
        if ny < nx - 1e-12:
            y += sy
            ny += sy_step
        elif nx < ny - 1e-12:
            x += sx
            nx += sx_step
        else:
            x += sx
            y += sy
            nx += sx_step
            ny += sy_step
        cells.append((x, y))
    return cells


def _inside(rect, x, y):
    return rect["x0"] <= x <= rect["x1"] and rect["y0"] <= y <= rect["y1"]


def _clamp(rect, x, y):
    return (min(max(x, rect["x0"]), rect["x1"]), min(max(y, rect["y0"]), rect["y1"]))


def _walk(mp, stride, field, start, blocked, steps):
    """Directions that walk downhill on `field` (the distance from the goal).

    When our own robots block the way we step aside instead of standing
    still: a line of robots that all want the same cell would otherwise never
    move again.
    """
    moves = _walk_once(mp, stride, field, start, blocked, steps)
    if not moves:
        moves = _walk_once(mp, stride, field, start, frozenset(), steps)
    return moves


def _walk_once(mp, stride, field, start, blocked, steps):
    """Directions that walk downhill on `field` (the distance from the goal).

    When a friend stands in the way we step aside (a cell one step further
    from the goal) instead of standing still.
    """
    moves = []
    cur = start
    for _ in range(steps):
        base = field[cur]
        if base <= 0:
            break
        best = -1
        bestd = base
        for n in (cur - 1, cur + 1, cur - stride, cur + stride):
            if mp[n] == WALL or n in blocked:
                continue
            d = field[n]
            if d < 0 or d >= bestd:
                continue
            best = n
            bestd = d
        if best < 0:
            bestd = base + 1
            for n in (cur - 1, cur + 1, cur - stride, cur + stride):
                if mp[n] == WALL or n in blocked:
                    continue
                d = field[n]
                if d < 0 or d >= bestd:
                    continue
                best = n
                bestd = d
        if best < 0:
            break
        delta = best - cur
        if delta == -1:
            moves.append("W")
        elif delta == 1:
            moves.append("E")
        elif delta == -stride:
            moves.append("N")
        else:
            moves.append("S")
        cur = best
    return moves


# ---------------------------------------------------------------- shared state


def _state(obs, team):
    st = team.get("st")
    if not isinstance(st, dict):
        st = {}
        team["st"] = st
    w, h = obs["width"], obs["height"]
    if st.get("w") != w or st.get("h") != h:
        st["w"], st["h"] = w, h
        st["stride"], st["map"] = _new_map(w, h)
        st["enemies"] = {}
        st["chargers"] = set()
        st["plan"] = None
    return st


def _observe(obs, st):
    """Fold what we see into the shared map and the enemy memory."""
    mp = st["map"]
    stride = st["stride"]
    chargers = st["chargers"]
    for y, row in enumerate(obs["view"]):
        off = (y + 1) * stride + 1
        for x, ch in enumerate(row):
            if ch == "#":
                mp[off + x] = WALL
            elif ch == ".":
                mp[off + x] = FLOOR
            elif ch == "C":
                mp[off + x] = CHARGER
                chargers.add((x, y))
    turn = obs["turn"]
    enemies = st["enemies"]
    for e in obs["enemies"]:
        enemies[e["id"]] = (turn, e["x"], e["y"], e["hp"], e["kind"], e["owner"])


def _cache(st, turn):
    c = _SCRATCH.get("c")
    if not isinstance(c, dict) or c.get("turn") != turn:
        c = {"turn": turn, "zone": None, "chargers": None, "goals": {}}
        _SCRATCH["c"] = c
    return c


def _charger_field(st, cache, mp, stride, spots):
    """Distance field towards the nearest charger spot."""
    field = cache["chargers"]
    if field is None:
        sources = []
        for (cx, cy) in spots:
            sources.append((cy + 1) * stride + (cx + 1))
        field = _bfs(mp, stride, sources)
        cache["chargers"] = field
    return field


def _goal_field(st, cache, mp, stride, goal):
    """Distance field towards `goal` (cached for this turn)."""
    goals = cache["goals"]
    key = (goal[1] + 1) * stride + (goal[0] + 1)
    field = goals.get(key)
    if field is None:
        field = _bfs(mp, stride, [key])
        if len(goals) > 3:
            goals.clear()
        goals[key] = field
    return field


def _zone_field(st, cache, mp, stride, rect):
    """Distance field towards the safe rectangle."""
    field = cache["zone"]
    if field is None:
        sources = []
        for y in range(max(0, rect["y0"]), min(st["h"] - 1, rect["y1"]) + 1):
            off = (y + 1) * stride + 1
            for x in range(max(0, rect["x0"]), min(st["w"] - 1, rect["x1"]) + 1):
                sources.append(off + x)
        field = _bfs(mp, stride, sources)
        cache["zone"] = field
    return field


# ---------------------------------------------------------------- the plan


def _charger_spot(st, safe, cx, cy):
    """A cell from which `charger` can be used, inside the safe zone if we
    can manage it."""
    if _inside(safe, cx, cy):
        return (cx, cy)
    for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        nx, ny = cx + dx, cy + dy
        if _inside(safe, nx, ny) and st["map"][(ny + 1) * st["stride"] + (nx + 1)] != WALL:
            return (nx, ny)
    return (cx, cy)


def _floor_inside(st, safe, ax, ay):
    """The known floor cell inside `safe` that is nearest to (ax, ay)."""
    mp = st["map"]
    stride = st["stride"]
    best = None
    best_key = None
    for y in range(max(0, safe["y0"]), min(st["h"] - 1, safe["y1"]) + 1):
        off = (y + 1) * stride + 1
        for x in range(max(0, safe["x0"]), min(st["w"] - 1, safe["x1"]) + 1):
            if mp[off + x] not in (FLOOR, CHARGER):
                continue
            key = abs(x - ax) + abs(y - ay)
            if best_key is None or key < best_key:
                best_key = key
                best = (x, y)
    return best


def _posts(st, safe, base):
    """Cells around `base` where the units can stand without piling up."""
    mp = st["map"]
    stride = st["stride"]
    out = []
    for dx, dy in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (-1, -1),
                   (1, -1), (-1, 1), (2, 0), (-2, 0), (0, 2), (0, -2), (2, 1),
                   (-2, -1), (1, 2), (-1, -2), (2, 2), (-2, -2)):
        x, y = base[0] + dx, base[1] + dy
        if not _inside(safe, x, y):
            continue
        if mp[(y + 1) * stride + (x + 1)] == WALL:
            continue
        out.append((x, y))
        if len(out) >= 14:
            break
    return out


def _anchor(st, obs):
    """Where the enemy was last seen (None when we have no idea)."""
    turn = obs["turn"]
    best = None
    best_key = None
    for eid, rec in (st["enemies"] or {}).items():
        t, x, y, hp, kind, owner = rec
        age = turn - t
        if age > 60:
            continue
        key = (age - (25 if kind == "avatar" else 0), age)
        if best_key is None or key < best_key:
            best_key = key
            best = (x, y)
    return best


def _hunt(st, obs):
    """The enemies worth chasing: what we see now, else the last sighting."""
    seen = obs["enemies"]
    if seen:
        return seen
    turn = obs["turn"]
    best = None
    best_key = None
    for eid, rec in (st["enemies"] or {}).items():
        t, x, y, hp, kind, owner = rec
        age = turn - t
        if age > 60:
            continue
        key = (age - (25 if kind == "avatar" else 0), age)
        if best_key is None or key < best_key:
            best_key = key
            best = {"id": eid, "x": x, "y": y, "hp": hp, "kind": kind}
    return [best] if best else []


def _plan(obs, st, units):
    """The squad's shared plan for this turn: where to hold, what to hit."""
    zone = obs["zone"]
    safe = zone["next"] or zone["current"]
    spots = []
    for (cx, cy) in st["chargers"]:
        spot = _charger_spot(st, safe, cx, cy)
        if spot is not None and spot not in spots:
            spots.append(spot)
    midx = (safe["x0"] + safe["x1"]) // 2
    midy = (safe["y0"] + safe["y1"]) // 2
    spots.sort(key=lambda c: (abs(c[0] - midx) + abs(c[1] - midy), c))
    # the squad holds around the middle of the zone: the next zone is drawn
    # inside this one, so the middle is the last place to be cut off.
    cx = (safe["x0"] + safe["x1"]) // 2
    cy = (safe["y0"] + safe["y1"]) // 2
    base = st.get("base")
    if (not isinstance(base, tuple) or len(base) != 2
            or not _inside(safe, base[0], base[1])):
        base = _floor_inside(st, safe, cx, cy)
        if base is None:
            base = (min(max(cx, safe["x0"]), safe["x1"]), min(max(cy, safe["y0"]), safe["y1"]))
        # ... but a charger close to that middle is worth more than the middle
        # itself: the squad fights where it refuels.
        if spots:
            near = min(spots, key=lambda c: (abs(c[0] - base[0]) + abs(c[1] - base[1]), c))
            if (_inside(safe, near[0], near[1])
                    and abs(near[0] - base[0]) + abs(near[1] - base[1]) <= 12):
                base = near
    st["base"] = base
    # only the chargers near our camp: the squad refuels where it fights
    near_spots = [c for c in spots if abs(c[0] - base[0]) + abs(c[1] - base[1]) <= 12]
    if not near_spots:
        near_spots = spots[:1]
    ring = _posts(st, safe, base)
    # the front of the line points at the last place we saw an enemy
    anchor = _anchor(st, obs)
    front = None
    if anchor is not None:
        def front_key(c):
            dot = (c[0] - base[0]) * (anchor[0] - base[0]) + (c[1] - base[1]) * (anchor[1] - base[1])
            return (-dot, abs(c[0] - anchor[0]) + abs(c[1] - anchor[1]), c)
        ring = sorted(ring, key=front_key)
        front = anchor
    # every robot gets a cell of its own: a line of robots that all want the
    # same cell never move again.  The melee stand in front of the ranged.
    posts = {}
    melee_cells = []
    ranged_cells = []
    if front is not None:
        melee_cells = ring[:3]
        ranged_cells = ring[-2:]
    else:
        melee_cells = ring[6:9]
        ranged_cells = ring[1:3]
    melee_i = 0
    ranged_i = 0
    for u in units:
        if u["kind"] == "avatar":
            continue
        slot = u["slot"] or 0
        if u["kind"] == "melee":
            cell = melee_cells[melee_i] if melee_i < len(melee_cells) else base
            melee_i += 1
        else:
            cell = ranged_cells[ranged_i] if ranged_i < len(ranged_cells) else base
            ranged_i += 1
        posts[slot] = cell
    # the target everybody shoots at: the enemy that dies soonest and is worth
    # the most (an avatar takes a whole player out of the game).
    focus = None
    focus_score = None
    for e in obs["enemies"]:
        value = 45 if e["kind"] == "avatar" else (12 if e["kind"] in ("melee", "ranged") else 4)
        score = value / float(max(1, e["hp"]))
        if focus_score is None or score > focus_score:
            focus_score = score
            focus = e["id"]
    return {"turn": obs["turn"], "base": base, "safe": safe, "posts": posts,
            "charger_spots": near_spots, "focus": focus, "anchor": anchor}


def _get_plan(obs, st, units):
    plan = st.get("plan")
    if not isinstance(plan, dict) or plan.get("turn") != obs["turn"]:
        plan = _plan(obs, st, units)
        st["plan"] = plan
    return plan


# ---------------------------------------------------------------- targeting


def _target(unit, enemies, atk, reach, mp, stride, focus=None):
    """The enemy we want to hit now: one we can finish this turn first, then
    the enemy avatar (an elimination is worth a lot), then the weakest."""
    x, y = unit["x"], unit["y"]
    best = None
    best_key = None
    for e in enemies:
        dx = e["x"] - x
        dy = e["y"] - y
        if dx * dx + dy * dy > reach * reach + 0.01:
            continue
        if not _los(mp, stride, x, y, e["x"], e["y"]):
            continue
        hp = e["hp"]
        eff = hp / 3.0 if e["kind"] == "avatar" else float(hp)
        if focus is not None and e["id"] == focus:
            eff *= 0.5
        key = (0 if hp <= atk else 1, eff / atk, dx * dx + dy * dy)
        if best_key is None or key < best_key:
            best_key = key
            best = e
    return best


def _nearest(unit, enemies):
    x, y = unit["x"], unit["y"]
    best = None
    best_d = None
    for e in enemies:
        dx = e["x"] - x
        dy = e["y"] - y
        d2 = dx * dx + dy * dy
        if best_d is None or d2 < best_d:
            best_d = d2
            best = e
    return best, best_d


# ---------------------------------------------------------------- helpers


def _walk_to(st, cache, mp, stride, unit, blocked, goals, steps):
    """Walk towards the first goal that can be reached."""
    start = (unit["y"] + 1) * stride + (unit["x"] + 1)
    for goal in goals:
        if goal is None:
            continue
        field = _goal_field(st, cache, mp, stride, goal)
        if field[start] < 0:
            continue
        moves = _walk(mp, stride, field, start, blocked, steps)
        if moves:
            return moves
    return []


def _charger_goal(st, unit, safe, mp, stride):
    """The charger spot this robot should head for (nearest one in the zone)."""
    here = (unit["x"], unit["y"])
    best = None
    best_key = None
    for (cx, cy) in st["chargers"]:
        spot = _charger_spot(st, safe, cx, cy)
        if spot is None:
            continue
        key = (abs(spot[0] - here[0]) + abs(spot[1] - here[1]), spot)
        if best_key is None or key < best_key:
            best_key = key
            best = spot
    return best


# ---------------------------------------------------------------- per kind


def _chase_goal(unit, hunt, plan, safe):
    """Where to chase: the enemy we saw, but never far from our camp."""
    if not hunt:
        return None
    pick = hunt[(unit.get("slot") or 0) % len(hunt)]
    if not _inside(safe, pick["x"], pick["y"]):
        return None
    if abs(pick["x"] - unit["x"]) + abs(pick["y"] - unit["y"]) > 6:
        return None
    return (pick["x"], pick["y"])


def _energy_order(obs, st, unit, memory, plan, units, cache, blocked, steps, mp, stride):
    """Charge when the battery gets low; a robot that stops is dead weight."""
    if unit["kind"] == "avatar":
        return None
    maxe = unit["max_energy"] or 1
    energy = unit["energy"]
    cost = 1 if unit["kind"] == "scout" else 2
    # standing next to a charger: fill up without moving
    here_charger = False
    for (cx, cy) in st["chargers"]:
        if abs(cx - unit["x"]) + abs(cy - unit["y"]) <= 1:
            here_charger = True
            break
    if here_charger:
        if energy >= maxe - 2:
            memory["charge"] = False
            return None
        memory["charge"] = True
        return {"charge": True}
    spots = plan["charger_spots"]
    if not spots:
        return None
    field = _charger_field(st, cache, mp, stride, spots)
    here = (unit["y"] + 1) * stride + (unit["x"] + 1)
    dist = field[here]
    if dist < 0:
        dist = 999
    # the battery has to last for the walk to the charger and the fight after
    # it: we leave early enough to arrive with something left
    need = dist * cost + 30
    if energy > need and not memory.get("charge"):
        return None
    memory["charge"] = True
    moves = _walk(mp, stride, field, here, blocked, steps)
    if moves:
        return {"move": moves}
    return None


def _do_melee(obs, st, unit, memory, plan, units, cache):
    rules = obs["rules"]["kinds"]["melee"]
    atk = rules["attack"]
    reach = rules["range"]
    mp = st["map"]
    stride = st["stride"]
    enemies = obs["enemies"]
    x, y = unit["x"], unit["y"]
    steps = unit.get("steps", 1)
    safe = plan["safe"]
    blocked = set()
    for u in units:
        if u["id"] != unit["id"]:
            blocked.add((u["y"] + 1) * stride + (u["x"] + 1))

    # out of the safe zone: walk in, that beats everything
    if not _inside(safe, x, y):
        field = _zone_field(st, cache, mp, stride, safe)
        moves = _walk(mp, stride, field, (y + 1) * stride + (x + 1), blocked, steps)
        return {"move": moves} if moves else {}

    target = _target(unit, enemies, atk, reach, mp, stride, plan.get("focus"))
    eorder = _energy_order(obs, st, unit, memory, plan, units, cache, blocked, steps, mp, stride)
    if eorder is not None and not (target is not None and target["hp"] <= atk):
        return eorder
    if target is not None:
        if unit["hp"] * 100 < unit["max_hp"] * 15:
            avatar = None
            for u in units:
                if u["kind"] == "avatar":
                    avatar = u
            if avatar is not None:
                moves = _walk_to(st, cache, mp, stride, unit, blocked,
                                 [(avatar["x"], avatar["y"])], steps)
                if moves:
                    return {"move": moves}
        return {"attack": target["id"]}

    # dash onto something out of reach
    blink = rules.get("blink")
    if blink and unit.get("blink_ready_in", 1) == 0 and unit["energy"] >= blink["energy"] + 2:
        enemy_cells = {}
        for e in enemies:
            enemy_cells[(e["y"] + 1) * stride + (e["x"] + 1)] = e
        best = None
        best_key = None
        for e in enemies:
            dx = e["x"] - x
            dy = e["y"] - y
            d2 = dx * dx + dy * dy
            if d2 > blink["range"] * blink["range"] or d2 <= 5:
                continue
            path = _ray_cells(x, y, e["x"], e["y"])
            if any(mp[(c[1] + 1) * stride + (c[0] + 1)] == WALL for c in path):
                continue
            hit = None
            for c in path:
                if (c[1] + 1) * stride + (c[0] + 1) in enemy_cells:
                    hit = c
                    break
            if hit is None:
                continue
            land = None
            for c in reversed(path[:-1]):
                idx = (c[1] + 1) * stride + (c[0] + 1)
                if idx in blocked or idx in enemy_cells:
                    continue
                land = c
                break
            if land is None:
                continue
            key = (0 if e["kind"] == "avatar" else 1, d2)
            if best_key is None or key < best_key:
                best_key = key
                best = (e["x"], e["y"])
        if best is not None:
            return {"blink": [best[0], best[1]]}

    # hunt: what we see, else where we saw them last
    goals = []
    chase = _chase_goal(unit, _hunt(st, obs), plan, safe)
    if chase is not None:
        goals.append(chase)
    goals.append(plan["posts"].get(unit.get("slot"), plan["base"]))
    moves = _walk_to(st, cache, mp, stride, unit, blocked, goals, steps)
    if moves:
        return {"move": moves}
    return {}


def _do_ranged(obs, st, unit, memory, plan, units, cache):
    rules = obs["rules"]["kinds"]["ranged"]
    atk = rules["attack"]
    reach = rules["range"]
    mp = st["map"]
    stride = st["stride"]
    enemies = obs["enemies"]
    x, y = unit["x"], unit["y"]
    steps = unit.get("steps", 1)
    safe = plan["safe"]
    blocked = set()
    for u in units:
        if u["id"] != unit["id"]:
            blocked.add((u["y"] + 1) * stride + (u["x"] + 1))

    if not _inside(safe, x, y):
        field = _zone_field(st, cache, mp, stride, safe)
        moves = _walk(mp, stride, field, (y + 1) * stride + (x + 1), blocked, steps)
        return {"move": moves} if moves else {}

    target = _target(unit, enemies, atk, reach, mp, stride, plan.get("focus"))
    order = _energy_order(obs, st, unit, memory, plan, units, cache, blocked, steps, mp, stride)
    if order is not None and not (target is not None and target["hp"] <= atk):
        return order
    near, near_d = _nearest(unit, enemies)
    if target is not None:
        # a melee next to us: step back while we still shoot
        if near_d is not None and near_d <= 4 and target["hp"] > atk and steps > 0:
            goal = _clamp(safe, 2 * x - near["x"], 2 * y - near["y"])
            moves = _walk_to(st, cache, mp, stride, unit, blocked, [goal], steps)
            if moves:
                return {"move": moves}
        return {"attack": target["id"]}
    if near is not None and near_d is not None and near_d <= 4 and steps > 0:
        goal = _clamp(safe, 2 * x - near["x"], 2 * y - near["y"])
        moves = _walk_to(st, cache, mp, stride, unit, blocked, [goal], steps)
        if moves:
            return {"move": moves}
    goals = []
    chase = _chase_goal(unit, _hunt(st, obs), plan, safe)
    if chase is not None:
        goals.append(chase)
    goals.append(plan["posts"].get(unit.get("slot"), plan["base"]))
    moves = _walk_to(st, cache, mp, stride, unit, blocked, goals, steps)
    if moves:
        return {"move": moves}
    return {}


def _do_scout(obs, st, unit, memory, plan, units, cache):
    rules = obs["rules"]["kinds"]["scout"]
    pulse = rules.get("pulse")
    mp = st["map"]
    stride = st["stride"]
    enemies = obs["enemies"]
    x, y = unit["x"], unit["y"]
    steps = unit.get("steps", 2)
    safe = plan["safe"]
    blocked = set()
    for u in units:
        if u["id"] != unit["id"]:
            blocked.add((u["y"] + 1) * stride + (u["x"] + 1))

    if not _inside(safe, x, y):
        field = _zone_field(st, cache, mp, stride, safe)
        moves = _walk(mp, stride, field, (y + 1) * stride + (x + 1), blocked, steps)
        return {"move": moves} if moves else {}

    if pulse and unit.get("pulse_ready_in", 1) == 0 and unit["energy"] >= pulse["energy"] + 2:
        radius = pulse["radius"]
        hits = []
        for e in enemies:
            dx = e["x"] - x
            dy = e["y"] - y
            if dx * dx + dy * dy <= radius * radius and _los(mp, stride, x, y, e["x"], e["y"]):
                hits.append(e)
        if hits:
            worth = False
            for e in hits:
                if e["kind"] == "avatar":
                    worth = True
                else:
                    for u in units:
                        if u["kind"] == "avatar":
                            continue
                        ux = u["x"] - e["x"]
                        uy = u["y"] - e["y"]
                        if ux * ux + uy * uy <= 4:
                            worth = True
            if worth or len(hits) >= 2:
                return {"pulse": True}

    near, near_d = _nearest(unit, enemies)
    order = _energy_order(obs, st, unit, memory, plan, units, cache, blocked, steps, mp, stride)
    if order is not None:
        return order
    if near is not None and near_d is not None and near_d <= 16:
        goal = _clamp(safe, 2 * x - near["x"], 2 * y - near["y"])
        moves = _walk_to(st, cache, mp, stride, unit, blocked, [goal, plan["base"]], steps)
        if moves:
            return {"move": moves}
    # no enemy around: sweep the safe zone, our eyes are worth more than our
    # hideout
    sweep = obs["turn"] // 8
    dirs = ((1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1))
    dx, dy = dirs[sweep % len(dirs)]
    base = plan["base"]
    goal = _clamp(safe, base[0] + dx * 9, base[1] + dy * 7)
    moves = _walk_to(st, cache, mp, stride, unit, blocked, [goal], steps)
    if moves:
        return {"move": moves}
    moves = _walk_to(st, cache, mp, stride, unit, blocked, [plan["base"]], steps)
    if moves:
        return {"move": moves}
    return {}


def _do_avatar(obs, st, unit, memory, plan, units, cache):
    rules = obs["rules"]["avatar"]
    atk = rules["attack"]
    reach = rules["range"]
    mp = st["map"]
    stride = st["stride"]
    enemies = obs["enemies"]
    x, y = unit["x"], unit["y"]
    steps = unit.get("steps", 1)
    safe = plan["safe"]
    blocked = set()
    for u in units:
        if u["id"] != unit["id"]:
            blocked.add((u["y"] + 1) * stride + (u["x"] + 1))

    if not _inside(safe, x, y):
        field = _zone_field(st, cache, mp, stride, safe)
        moves = _walk(mp, stride, field, (y + 1) * stride + (x + 1), blocked, steps)
        return {"move": moves} if moves else {}

    # repair a robot beside us
    adjacent = []
    for u in units:
        if u["kind"] == "avatar":
            continue
        if abs(u["x"] - x) + abs(u["y"] - y) == 1:
            adjacent.append(u)
    threatened = None
    for e in enemies:
        for u in adjacent:
            ex = e["x"] - u["x"]
            ey = e["y"] - u["y"]
            if ex * ex + ey * ey <= 36:
                threatened = u
                break
        if threatened is not None:
            break
    if adjacent:
        stopped = [u for u in adjacent if u["energy"] == 0]
        if stopped:
            st["repair_target"] = stopped[0]["id"]
            return {"repair": stopped[0]["id"]}
        if threatened is None:
            hurt = [u for u in adjacent if u["hp"] * 100 < u["max_hp"] * 55]
            if hurt:
                hurt.sort(key=lambda u: (u["hp"], u["id"]))
                st["repair_target"] = hurt[0]["id"]
                return {"repair": hurt[0]["id"]}
    st["repair_target"] = None

    target = _target(unit, enemies, atk, reach, mp, stride, plan.get("focus"))
    if target is not None and target["hp"] <= atk:
        return {"attack": target["id"]}

    asleep = [u for u in units if u["kind"] != "avatar" and u["energy"] == 0]
    if asleep:
        pick = min(asleep, key=lambda u: (abs(u["x"] - x) + abs(u["y"] - y), u["id"]))
        if abs(pick["x"] - x) + abs(pick["y"] - y) > 1:
            moves = _walk_to(st, cache, mp, stride, unit, blocked, [(pick["x"], pick["y"])], steps)
            if moves:
                return {"move": moves}

    near, near_d = _nearest(unit, enemies)
    if near is not None and near_d is not None and near_d <= 9 and steps > 0:
        goal = _clamp(safe, 2 * x - near["x"], 2 * y - near["y"])
        moves = _walk_to(st, cache, mp, stride, unit, blocked, [goal], steps)
        if moves:
            return {"move": moves}
    # stay with the squad: we are the only repair shop they have
    friends = [u for u in units if u["kind"] != "avatar"]
    if friends:
        fx = sum(u["x"] for u in friends) // len(friends)
        fy = sum(u["y"] for u in friends) // len(friends)
        goal = _clamp(safe, fx, fy)
        moves = _walk_to(st, cache, mp, stride, unit, blocked, [goal], steps)
        if moves:
            return {"move": moves}
    moves = _walk_to(st, cache, mp, stride, unit, blocked, [plan["base"]], steps)
    if moves:
        return {"move": moves}
    return {}


# ---------------------------------------------------------------- entry


def step(obs, memory, team):
    st = _state(obs, team)
    _observe(obs, st)
    units = obs["units"]
    unit = None
    for u in units:
        if u["id"] == obs["me"]:
            unit = u
            break
    if unit is None:
        return {}, memory
    if not isinstance(memory, dict):
        memory = {}
    if unit.get("stunned"):
        return {}, memory
    if unit["kind"] != "avatar" and unit["energy"] == 0:
        return {}, memory
    plan = _get_plan(obs, st, units)
    cache = _cache(st, obs["turn"])
    kind = unit["kind"]
    if kind == "melee":
        order = _do_melee(obs, st, unit, memory, plan, units, cache)
    elif kind == "ranged":
        order = _do_ranged(obs, st, unit, memory, plan, units, cache)
    elif kind == "scout":
        order = _do_scout(obs, st, unit, memory, plan, units, cache)
    else:
        order = _do_avatar(obs, st, unit, memory, plan, units, cache)
    return order, memory
