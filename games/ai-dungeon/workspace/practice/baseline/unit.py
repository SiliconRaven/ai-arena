"""Claude team, v9 (rules v0.8): one program for every unit (the avatar, melee, ranged and scout robots), dispatched
on the unit's kind; a copy of v7 (teams/claude/v7/unit.py) for the squad 3 melee + 2 ranged + scout.

v9 changes (see NOTES.md): v8's v0.8 stun bookkeeping (`stunned` is a count of void turns: an enemy stunned for two
or more coming turns cannot hit after one more move either; enemy stun immunity runs from the stun's last void
turn); a switch `RANGED` for where the ranged robots fight (v7's code, inside the deathball, or kiting at range).

Every number (hp, attack, ranges, speeds, energy, prices, zone, repair, dash, pulse) is read from obs["rules"] and
the units' own fields (`max_hp`, `max_energy`, `steps`, `blink_ready_in`, `pulse_ready_in`, `stunned`,
`stun_immune_until`); nothing about the rules is hard-coded, and a null `blink` or `pulse` just switches that skill
off.

v7 changes (see NOTES.md): v6's stealth code is removed (the rule is gone: hiding, dodging, ghosts of hidden
enemies); an enemy dash at a cell counts as blocked when one of our other units stands on its path before that cell
(the dash strikes the first of ours on the path, and dashes resolve before anyone walks), so the avatar and the scout
may stand behind our fighters; the scout also pulses when armed enemies that closed in since last turn are within its
radius plus their steps (melee walking into our line end inside it after their move: the pulse resolves after all
moves), waits one step (not two) from our front fighter, and steps to a pulse spot when it can take one turn of hits
(not two).

v6 adds (see NOTES.md): the dash (`{"blink": [x, y]}` strikes the first enemy on the line-of-sight path and lands on
the last free cell of it; dashes resolve before anyone walks, so a ready enemy dasher within its range cannot be
outrun) planned over every aimable cell, so a path can go through one enemy to the one we want, or at the cell of an
enemy we cannot walk to (landing just short); the scout's pulse (stun everything armed within its radius when a fight
is on, approach a pulse spot only when it can take the hits, then back off while the enemies are stunned); stunned
units: our own wait (their orders are void), stunned enemies count as harmless for the coming turn (free hits; our
fighters commit), and enemy stun immunity is tracked from the pulses and stuns we see.

v5's notes follow. Each unit keeps its own memory (the map it has seen, enemies last seen, its own mode); units
share nothing but the observation. Team coordination is done by computing the same deterministic function of the
shared observation in every unit (the focus-fire allocation), never by passing state.

Core ideas (v4): the threat model knows what each enemy can hit this turn (from where it stands, after walking its
steps if its kind may move and attack, after a ready blink); fighters do not step into reach without local
superiority, queue attacks while holding, focus fire without overkill (enemy avatars first); melee strike whenever a
walk-and-hit or blink-and-hit lands; the avatar keeps out of reach, goes to the next zone and repairs; scouts watch the
next zone; before sudden death the team pushes.

v5 adds: upgraded maxima for repairs and charging; the zone first (a unit outside, or outside the next zone with its
shrink due, walks in before anything but a finishing shot; the avatar weighs the zone's burn like a hit and its home
spot is always inside the target zone); the avatar flees toward its own fighters; ranged robots stand and shoot an
enemy that threatens the avatar instead of kiting; with two or more opponents still in, a fight is started only
with more local superiority.
"""
import math

DIRS = (("N", 0, -1), ("E", 1, 0), ("S", 0, 1), ("W", -1, 0))
TRACE = None          # local debugging only: (first turn, last turn) to print this unit's decisions
PRE_WALK = 30         # steps: before the first announcement, a charger this far is worth settling by
PRE_EXPLORE = 20      # steps: before the first announcement, the avatar looks for chargers this far around
NEAR_CHARGER = 12     # steps: an idle robot tops up at a charger this close even when not low
ESCORT_MEMORY = 20    # turns: enemies seen this recently ...
ESCORT_RADIUS = 16    # cells: ... this close make the avatar travel behind its robots
PUSH_RATIO = 1.25     # final zone: push when our squad's attack x hp is this many times the enemy player's
SUDDEN_PUSH = 20      # turns: this close to sudden death (which burns everyone alike) ...
SUDDEN_RATIO = 0.9    # ... push already at this ratio: waiting only ends in a shared loss
PULSE_RESERVE = 20    # energy a scout keeps beyond the pulse's cost
DASH_RESERVE = 10     # turns of acting a melee keeps in energy beyond the dash's cost
FAR_LEASH = 18        # cells: while the avatar explores, robots stay put unless it gets this far
FFA_BAR = 1.5         # x the usual local-superiority bar while two or more opponents are in
SHIELD = True         # an enemy dash at a cell is blocked by a unit of ours standing on its path before that cell
INCOMING = True       # the scout also pulses at armed enemies closing in to within its radius this turn
STEP_IN_TURNS = 1     # turns of hits the scout must be able to take to step to a pulse spot
WAIT_GAP = 1          # steps from our front fighter at which the scout waits with its pulse (nearly) ready
# v9: where the ranged robots fight. "v7": v7's (v6's) ranged code unchanged; "ball": inside the deathball, within
# BALL_LEASH of the avatar and not ahead of our nearest melee, backing off toward our melee and avatar; "kite": the
# kite reference's back-off (experiments/kiting/kite/ranged.py: step away while a shorter-ranged enemy is within its
# steps plus reach in walking distance), no leash to the avatar, close in only to the edge of shorter-ranged reach
BALL_LEASH = 5        # cells: ball mode, how far from the avatar a ranged robot goes in a fight
SCOUT_BEHIND = False  # the waiting scout prefers cells no nearer the enemy than our front fighter (measured: no gain)
RANGED = "v7"         # chosen (NOTES.md), seeds 1-20: v7's code 145/200, ball 142/200, kite 136/200

def _wall_table():
    table = bytearray(256)
    table[ord("#")] = 1
    return bytes(table)


WALL = _wall_table()
KNOWN_WALL = bytes(1 if chr(i) in "# " else 0 for i in range(256))     # unknown cells count as walls


# ---------------------------------------------------------------- memory


def new_memory(obs):
    w, h = obs["width"], obs["height"]
    rows = ["#" * w] + ["#" + " " * (w - 2) + "#" for _ in range(h - 2)] + ["#" * w]
    return {"rows": rows, "chargers": [], "seen": {}, "mode": None, "stuck": 0, "last": None}


def remember(memory, obs):
    rows, chargers = memory["rows"], memory["chargers"]
    for y, line in enumerate(obs["view"]):
        old = rows[y]
        if " " not in old or line.isspace():
            continue
        new = "".join(o if v == " " else v for v, o in zip(line, old))
        if new != old:
            rows[y] = new
            x = line.find("C")
            while x >= 0:
                if (x, y) not in chargers:
                    chargers.append((x, y))
                x = line.find("C", x + 1)
    seen = memory["seen"]
    turn = obs["turn"]
    blinked = memory.setdefault("blinked", {})
    for b in obs.get("blinks") or ():
        if b.get("owner") != obs["you"]:
            blinked[b["unit"]] = turn                          # its blink cools down from here
    # stuns: an enemy stunned now (its orders of the coming turn void) or newly stunned by a pulse we saw is immune
    # to stuns until turn + 1 + stun_immunity (the engine's stun_immune); enemy pulses start their cooldown here
    immunity = next((k["pulse"].get("stun_immunity", 0) for k in obs["rules"]["kinds"].values()
                     if isinstance(k.get("pulse"), dict)), 0)
    immune = memory.setdefault("immune", {})
    pulsed = memory.setdefault("pulsed", {})
    # v0.8 (from v8): a stun voids `stun_turns` turns; immunity runs `stun_immunity` turns past the last void one (the
    # engine's stun_immune). A unit hit while neither stunned nor immune was stunned by that pulse.
    stun_turns = next((k["pulse"].get("stun_turns", 1) for k in obs["rules"]["kinds"].values()
                       if isinstance(k.get("pulse"), dict)), 1)
    for q in obs.get("pulses") or ():
        if q.get("owner") != obs["you"]:
            pulsed[q["unit"]] = turn
        for h in q.get("hit") or ():
            if immune.get(h, -1) < turn + 1:
                immune[h] = turn + stun_turns + immunity
    for e in obs["enemies"]:
        if e.get("stunned"):
            immune[e["id"]] = max(immune.get(e["id"], -1), turn + int(e["stunned"]) + immunity)
    for uid in [u for u, t in immune.items() if t < turn]:
        del immune[uid]
    visible = obs["view"]
    # where the enemies seen last turn stood (the scout's guess at who is closing in)
    memory["prev"] = {uid: (v[0], v[1]) for uid, v in seen.items() if v[2] == turn - 1}
    for e in obs["enemies"]:
        seen[e["id"]] = (e["x"], e["y"], turn, e["kind"], e["hp"], e["owner"])
    present = {e["id"] for e in obs["enemies"]}
    alive = obs["in"]
    for uid in list(seen):
        x, y, t, kind, hp, owner = seen[uid]
        gone = uid not in present and visible[y][x] != " "
        if not alive[owner] or gone or turn - t > 60:
            del seen[uid]


# ---------------------------------------------------------------- geometry


def los(rows, x, y, tx, ty):
    """Integer port of game/sight.py line_visible over the known map (unknown cells count as open)."""
    dx, dy = tx - x, ty - y
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    adx, ady = abs(dx), abs(dy)
    i = j = 0
    while x != tx or y != ty:
        if ady == 0 or (adx != 0 and (2 * i + 1) * ady < (2 * j + 1) * adx):
            x += sx
            i += 1
        elif adx == 0 or (2 * j + 1) * adx < (2 * i + 1) * ady:
            y += sy
            j += 1
        else:
            if rows[y][x + sx] == "#" or rows[y + sy][x] == "#":
                return False
            x += sx
            y += sy
            i += 1
            j += 1
        if (x != tx or y != ty) and rows[y][x] == "#":
            return False
    return True


def ray(rows, x, y, tx, ty):
    """The dash's path (game/sight.py line_cells: the cells the line of sight's ray steps through, the start left out,
    the target last), or None when a known wall blocks the line of sight (the same integer walk as `los`)."""
    dx, dy = tx - x, ty - y
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    adx, ady = abs(dx), abs(dy)
    i = j = 0
    cells = []
    while x != tx or y != ty:
        if ady == 0 or (adx != 0 and (2 * i + 1) * ady < (2 * j + 1) * adx):
            x += sx
            i += 1
        elif adx == 0 or (2 * j + 1) * adx < (2 * i + 1) * ady:
            y += sy
            j += 1
        else:
            if rows[y][x + sx] == "#" or rows[y + sy][x] == "#":
                return None
            x += sx
            y += sy
            i += 1
            j += 1
        if (x != tx or y != ty) and rows[y][x] == "#":
            return None
        cells.append((x, y))
    return cells


def manhattan_reach(radius):
    """The farthest cell (in steps, four-way) still within `radius` (Euclidean): 1 at radius 1, 2 at 1.5 (the
    diagonal), at least 1."""
    r = int(radius)
    return max([1] + [abs(dx) + abs(dy) for dx in range(-r, r + 1) for dy in range(-r, r + 1)
                      if dx * dx + dy * dy <= radius * radius])


def reaches(rows, ax, ay, bx, by, radius):
    dx, dy = ax - bx, ay - by
    return dx * dx + dy * dy <= radius * radius and los(rows, ax, ay, bx, by)


def bfs(wall, w, sources, targets=()):
    """Walking distances (list, -1 unreached) from `sources` (flat indices); stops early once every target that is
    not a wall has been reached."""
    dist = [-1] * len(wall)
    frontier = []
    for s in sources:
        if dist[s] < 0 and not wall[s]:
            dist[s] = 0
            frontier.append(s)
    wanted = [t for t in targets if not wall[t]]
    d = 0
    while frontier:
        if wanted:
            wanted = [t for t in wanted if dist[t] < 0]
            if not wanted:
                break
        d += 1
        nxt = []
        for i in frontier:
            for j in (i - 1, i + 1, i - w, i + w):
                if dist[j] < 0 and not wall[j]:
                    dist[j] = d
                    nxt.append(j)
        frontier = nxt
    return dist


def bfs_find(wall, w, start, good, limit=10 ** 9):
    """The first cell (flat index) in walking order from `start` for which good(index) holds, or None."""
    seen = bytearray(len(wall))
    seen[start] = 1
    if good(start):
        return start
    frontier = [start]
    d = 0
    while frontier and d < limit:
        d += 1
        nxt = []
        for i in frontier:
            for j in (i - 1, i + 1, i - w, i + w):
                if not seen[j] and not wall[j]:
                    seen[j] = 1
                    if good(j):
                        return j
                    nxt.append(j)
        frontier = nxt
    return None


# ---------------------------------------------------------------- the turn's context


class Ctx:
    def __init__(self, obs, memory):
        self.obs, self.memory = obs, memory
        self.rules = obs["rules"]
        self.kinds = self.rules["kinds"]
        self.w, self.h = obs["width"], obs["height"]
        self.rows = memory["rows"]
        self.wall = "".join(self.rows).encode("latin-1").translate(WALL)
        self.units = obs["units"]
        self.me = next(u for u in self.units if u["id"] == obs["me"])
        self.here = (self.me["x"], self.me["y"])
        self.avatar = self.units[0] if self.units and self.units[0]["kind"] == "avatar" else None
        self.enemies = obs["enemies"]
        # armed enemies that can act next turn: a stunned one's orders are void (harmless for the coming turn);
        # `armed_all` keeps the stunned ones too (what may hit us after one more move)
        # (v0.8, from v8: one stunned for two or more coming turns cannot act after one more move either)
        self.armed_all = [e for e in self.enemies if not e["stopped"] and self.stats(e["kind"])["attack"] > 0
                          and (e.get("stunned") or 0) < 2]
        self.armed = [e for e in self.armed_all if not e.get("stunned")]
        self.occupied = {(u["x"], u["y"]) for u in self.units} | {(e["x"], e["y"]) for e in self.enemies}
        z = obs["zone"]
        self.zone = z
        self.target = z["next"] or z["current"]
        self._ok = None
        self._pads = None
        # the avatar and scouts treat a ready enemy blink as a threat; fighters accept the risk (it cannot be outrun)
        self.blink_aware = self.me["kind"] == "avatar" or self.kinds.get(self.me["kind"], {}).get("attack", 0) <= 0
        # our other units: a dash strikes the first of them on its path (they have not walked yet when dashes resolve)
        self.shields = {(u["x"], u["y"]) for u in self.units if u["id"] != self.me["id"]} if SHIELD else ()

    def zone_urgent(self, cell=None):
        """`cell` (default: here) is outside the next zone and the shrink starts soon for the walk in."""
        z = self.zone
        nxt = z["next"]
        cell = cell or self.here
        if not nxt or self.in_zone(cell, nxt):
            return not self.safe_zone_cell(cell)
        gap = max(nxt["x0"] - cell[0], 0, cell[0] - nxt["x1"]) + max(nxt["y0"] - cell[1], 0, cell[1] - nxt["y1"])
        return z["state"] == "shrinking" or (z["shrink_starts_in"] is not None
                                             and z["shrink_starts_in"] <= 2 * gap + 10)

    def avatar_threats(self):
        """Visible armed enemies that can hit our avatar now or after one move."""
        av = self.avatar
        if av is None:
            return []
        out = []
        for e in self.armed_all:
            s = self.stats(e["kind"])
            r = s["range"] + math.ceil(s["speed"]) * (2 if s.get("move_and_attack") else 1)
            if d2((e["x"], e["y"]), (av["x"], av["y"])) <= r * r or (
                    self.blink_ready(e) and self.can_hit(e, (av["x"], av["y"]), blink=True)):
                out.append(e)
        return out

    def pads(self):
        """Cells on and beside known chargers (where robots charge)."""
        if self._pads is None:
            self._pads = {(c[0] + dx, c[1] + dy) for c in self.memory["chargers"] for _, dx, dy in DIRS + (("", 0, 0),)}
        return self._pads

    def ok_chargers(self):
        """Known chargers that are safe from the zone for now (inside, not on a moving edge, no walk-in due)."""
        if self._ok is None:
            self._ok = [c for c in self.memory["chargers"] if self.safe_zone_cell(c) and not self.zone_urgent(c)]
        return self._ok

    def stats(self, kind):
        return self.rules["avatar"] if kind == "avatar" else self.kinds[kind]

    def idx(self, cell):
        return cell[1] * self.w + cell[0]

    def cell(self, i):
        return (i % self.w, i // self.w)

    def passable(self, cell):
        x, y = cell
        return 0 < x < self.w - 1 and 0 < y < self.h - 1 and not self.wall[y * self.w + x]

    def blink_ready(self, e):
        """Enemy `e` has a dash (it always strikes the first enemy on its path), and we have not seen it dash within
        its cooldown."""
        b = self.stats(e["kind"]).get("blink") if e["kind"] != "avatar" else None
        if not b:
            return False
        last = self.memory.get("blinked", {}).get(e["id"])
        return last is None or self.obs["turn"] - last >= b["cooldown"]

    def can_hit(self, e, cell, blink=None):
        """Enemy `e` can hit `cell` this turn: from where it stands; after walking its steps if its kind may move
        and attack; after a blink if it has one ready (`blink` None: as this unit's `blink_aware` says)."""
        s = self.stats(e["kind"])
        r = s["range"]
        ex, ey = e["x"], e["y"]
        if reaches(self.rows, ex, ey, cell[0], cell[1], r):
            return True
        steps = math.ceil(s["speed"])
        if s.get("move_and_attack") and abs(ex - cell[0]) + abs(ey - cell[1]) <= steps + manhattan_reach(r):
            return True
        if (self.blink_aware if blink is None else blink) and self.blink_ready(e):
            reach = s["blink"]["range"]                        # the dash strikes whatever of ours is on its path
            if d2((ex, ey), cell) <= reach * reach:
                path = ray(self.rows, ex, ey, cell[0], cell[1])
                if path is not None and not any(c in self.shields for c in path[:-1]):
                    return True
        return False

    def danger(self, cell):
        """Damage the visible armed enemies could deal to `cell` this turn."""
        return sum(self.stats(e["kind"])["attack"] for e in self.armed if self.can_hit(e, cell))

    def short_danger(self, cell, my_range):
        """Damage from visible armed enemies whose range is shorter than `my_range` (the ones worth kiting; their
        walk-and-hit counts, a blink does not: it cannot be outrun)."""
        return sum(self.stats(e["kind"])["attack"] for e in self.armed
                   if self.stats(e["kind"])["range"] < my_range and self.can_hit(e, cell, blink=False))

    def next_reach(self, e):
        """How far enemy `e` could strike from after one more move: range + steps (twice for walk-and-hit kinds),
        plus its blink range when it has one."""
        s = self.stats(e["kind"])
        steps = math.ceil(s["speed"])
        r = s["range"] + steps * (2 if s.get("move_and_attack") else 1)
        b = s.get("blink") if e["kind"] != "avatar" else None
        if b:
            r += b["range"]
        return r

    def stun_risk(self, cell):
        """How many enemy scouts whose pulse may be ready (none seen within its cooldown) could stun a unit of ours
        standing on `cell` this turn (within the radius plus a step's margin; 0 while our unit is immune)."""
        imm = self.me.get("stun_immune_until")
        if imm is not None and imm > self.obs["turn"] + 1:
            return 0
        n = 0
        turn = self.obs["turn"]
        for e in self.enemies:
            p = self.stats(e["kind"]).get("pulse") if e["kind"] != "avatar" else None
            if not p or e["stopped"] or e.get("stunned"):
                continue
            last = self.memory.get("pulsed", {}).get(e["id"])
            if last is not None and turn - last < p["cooldown"]:
                continue
            r = p["radius"] + 1
            if d2((e["x"], e["y"]), cell) <= r * r:
                n += 1
        return n

    def threat_next(self, cell):
        """How many visible armed enemies could reach `cell` after one more move."""
        return sum(1 for e in self.armed_all if d2((e["x"], e["y"]), cell) <= self.next_reach(e) ** 2)

    def steps(self):
        """How many steps this unit may walk this turn (the observation's `steps`; a fractional speed varies)."""
        st = self.me.get("steps")
        return int(st) if st is not None else int(self.stats(self.me["kind"])["speed"])

    def in_zone(self, cell, area=None, margin=0):
        a = area or self.zone["current"]
        return a["x0"] + margin <= cell[0] <= a["x1"] - margin and a["y0"] + margin <= cell[1] <= a["y1"] - margin

    def safe_zone_cell(self, cell):
        """Inside the current zone and not on an edge that is about to move."""
        if not self.in_zone(cell):
            return False
        z = self.zone
        soon = z["shrink_starts_in"] is not None and z["shrink_starts_in"] <= 2 * self.rules["zone"]["edge_period"]
        if z["next"] and (z["state"] == "shrinking" or soon):
            cur, nxt = z["current"], z["next"]
            x, y = cell
            if (cur["x0"] < nxt["x0"] and x <= cur["x0"] + 1) or (cur["x1"] > nxt["x1"] and x >= cur["x1"] - 1) \
                    or (cur["y0"] < nxt["y0"] and y <= cur["y0"] + 1) or (cur["y1"] > nxt["y1"] and y >= cur["y1"] - 1):
                return False
        return True

    def zone_bad(self, cell):
        return 0 if self.safe_zone_cell(cell) else (1 if self.in_zone(cell) else 2)

    def candidates(self, speed):
        """Cells this unit can end its move on: {cell: path}, staying put included (path [])."""
        here = self.here
        cands = {here: []}
        frontier = [(here, [])]
        for _ in range(speed):
            new = []
            for cell, path in frontier:
                for name, dx, dy in DIRS:
                    c = (cell[0] + dx, cell[1] + dy)
                    if c in cands or not self.passable(c) or c in self.occupied:
                        continue
                    cands[c] = path + [name]
                    new.append((c, cands[c]))
            frontier = new
        return cands

    def zone_wall(self, wall):
        """`wall` with every cell outside the current zone counted as a wall too."""
        a, w = self.zone["current"], self.w
        out = bytearray(b"\x01" * len(wall))
        for y in range(max(0, a["y0"]), min(self.h, a["y1"] + 1)):
            lo, hi = y * w + max(0, a["x0"]), y * w + min(w - 1, a["x1"]) + 1
            out[lo:hi] = wall[lo:hi]
        return bytes(out)

    def dist_from(self, goals, cands, known=False, inside=False):
        """Walking distance from each candidate cell to the nearest of `goals` (cells); None when unreachable.
        `known`: over seen floor only (else unknown cells count as floor). `inside` (v9): over cells inside the
        current zone only."""
        wall = self.wall
        if known:
            wall = "".join(self.rows).encode("latin-1").translate(KNOWN_WALL)
        if inside:
            wall = self.zone_wall(wall)
        d = bfs(wall, self.w, [self.idx(g) for g in goals], [self.idx(c) for c in cands])
        return {c: (d[self.idx(c)] if d[self.idx(c)] >= 0 else None) for c in cands}


def zone_walk(ctx, cands):
    """Out of the current zone, or outside the next one with its shrink due: the step that walks in fastest (the
    least danger among equals), or None when already in or no way in is known."""
    here = ctx.here
    burning = not ctx.in_zone(here)
    if not burning and not (ctx.zone_urgent() and not ctx.in_zone(here, ctx.target)):
        return None
    area = ctx.target
    width, height = area["x1"] - area["x0"] + 1, area["y1"] - area["y0"] + 1
    m = 1 if min(width, height) >= 5 else 0
    w = ctx.w
    goals = [y * w + x for y in range(area["y0"] + m, area["y1"] - m + 1) for x in range(area["x0"] + m, area["x1"] - m + 1)
             if not ctx.wall[y * w + x]]
    if not goals:
        return None
    d = bfs(ctx.wall, w, goals, [ctx.idx(c) for c in cands])
    dist = {c: d[ctx.idx(c)] for c in cands if d[ctx.idx(c)] >= 0}
    if not dist or here not in dist:
        return None
    best = min(dist, key=lambda c: (dist[c], ctx.danger(c), c != here))
    if best == here or dist[best] >= dist[here]:
        # v9: the way in may be blocked by a unit (one of ours stopped in a corridor): walk around the units
        blocked = bytearray(ctx.wall)
        for c in ctx.occupied:
            if c != here:
                blocked[ctx.idx(c)] = 1
        d = bfs(bytes(blocked), w, goals, [ctx.idx(c) for c in cands])
        dist = {c: d[ctx.idx(c)] for c in cands if d[ctx.idx(c)] >= 0}
        if here not in dist:
            return None
        best = min(dist, key=lambda c: (dist[c], ctx.danger(c), c != here))
        if best == here or dist[best] >= dist[here]:
            return None
    return move(cands[best])


def escorting(ctx, cell):
    """Enemies were seen near `cell` (the avatar's) lately: the avatar travels behind its robots."""
    turn = ctx.obs["turn"]
    return any(turn - v[2] <= ESCORT_MEMORY and d2(cell, (v[0], v[1])) <= ESCORT_RADIUS ** 2
               for v in ctx.memory["seen"].values())


def move(path):
    return {"move": path} if path else {}


def d2(a, b):
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2


# ---------------------------------------------------------------- team decisions shared by every unit


def max_hp(ctx, u):
    """The unit's maximum hp, upgrades included (the observation's `max_hp`)."""
    return u.get("max_hp") or ctx.stats(u["kind"])["hp"]


def max_energy(ctx, u):
    return u.get("max_energy") or ctx.stats(u["kind"]).get("max_energy") or 0


def heal_amount(ctx, u):
    a = ctx.rules["avatar"]
    return math.ceil(max_hp(ctx, u) * a["repair_hp_fraction"] - 1e-9)


def wants_repair(ctx, u):
    """A robot that should come to the avatar and stand still for a repair (same answer in every unit)."""
    s = ctx.kinds[u["kind"]]
    if u["energy"] == 0:
        return True
    heal = heal_amount(ctx, u)
    top = max_hp(ctx, u)
    if top - u["hp"] >= max(1, heal) and u["hp"] * 2 <= top:
        return True
    if u["energy"] * 2 <= max_energy(ctx, u) and not ctx.ok_chargers():
        return True                                        # no charger to go to: top up at the avatar
    return False


def can_take_repair(ctx, u):
    """A robot beside the avatar that a repair would help."""
    s = ctx.kinds[u["kind"]]
    a = ctx.rules["avatar"]
    return u["energy"] == 0 or u["hp"] < max_hp(ctx, u) or u["energy"] <= max_energy(ctx, u) - a["repair_energy"]


def allocate(ctx):
    """Focus fire: attacker id -> enemy id, for every own armed robot with an enemy in reach from where it stands.
    Avatars first, then targets this attacker can finish, then armed ones, lowest remaining hp."""
    rows = ctx.rows
    remaining = {e["id"]: e["hp"] for e in ctx.enemies}
    menace = {e["id"] for e in ctx.avatar_threats()}
    plans = []
    for u in ctx.units:
        if u["kind"] == "avatar" or not u["energy"] or u.get("stunned"):
            continue                                       # a stunned robot's orders are void this turn
        s = ctx.kinds[u["kind"]]
        if s["attack"] <= 0:
            continue
        r = s["range"]
        opts = [e for e in ctx.enemies if reaches(rows, u["x"], u["y"], e["x"], e["y"], r)]
        if opts:
            plans.append((len(opts), u["slot"], u, s["attack"], opts))
    plans.sort(key=lambda p: (p[0], p[1]))
    out = {}
    for _, _, u, attack, opts in plans:
        live = [e for e in opts if remaining[e["id"]] > 0] or opts

        def key(e):
            left = remaining[e["id"]]
            es = ctx.stats(e["kind"])
            return (e["kind"] != "avatar", left > attack, e["id"] not in menace, harmless(ctx, e),
                    left, e["id"])
        pick = min(live, key=key)
        out[u["id"]] = pick["id"]
        remaining[pick["id"]] -= attack
    return out


def harmless(ctx, e):
    """An enemy that neither attacks nor pulses (or is stopped): the last to shoot at."""
    es = ctx.stats(e["kind"])
    return e["stopped"] or (es["attack"] <= 0 and not es.get("pulse"))


def final_push(ctx, owner):
    """The zone is final and our whole squad clearly outweighs player `owner`'s (attack x hp, its units as last seen
    within ESCORT_MEMORY turns): everyone pushes in the same turn (the same answer in every unit), instead of both
    sides holding out of reach until max_turns."""
    z = ctx.zone
    if z["state"] != "final":
        return False
    sudden = z.get("sudden_death") or (z.get("sudden_death_in") is not None and z["sudden_death_in"] <= SUDDEN_PUSH)
    ours = sum(ctx.kinds[u["kind"]]["attack"] * u["hp"] for u in ctx.units
               if u["kind"] != "avatar" and u["energy"])
    turn = ctx.obs["turn"]
    theirs = sum(ctx.stats(kind)["attack"] * hp for x, y, t, kind, hp, o in ctx.memory["seen"].values()
                 if o == owner and turn - t <= ESCORT_MEMORY and kind != "avatar")
    return ours >= (SUDDEN_RATIO if sudden else PUSH_RATIO) * theirs


def ffa_bar(ctx):
    """With two or more opponents still in, a fight we start only weakens us for the others: ask for more local
    superiority (rank comes from outliving the others, not from kills)."""
    return FFA_BAR if sum(ctx.obs["in"]) > 2 else 1.0


def local_power(ctx, centre, radius):
    """(ours, theirs): attack x hp summed over armed units within `radius` of `centre`."""
    r2 = radius * radius
    ours = sum(ctx.kinds[u["kind"]]["attack"] * u["hp"] for u in ctx.units
               if u["kind"] != "avatar" and u["energy"] and not u.get("stunned")
               and d2((u["x"], u["y"]), centre) <= r2)
    theirs = sum(ctx.stats(e["kind"])["attack"] * e["hp"] for e in ctx.armed if d2((e["x"], e["y"]), centre) <= r2)
    return ours, theirs


# ---------------------------------------------------------------- fighters (ranged and melee robots)


def fighter(ctx):
    me, memory = ctx.me, ctx.memory
    s = ctx.kinds[me["kind"]]
    here, rows = ctx.here, ctx.rows
    rng = s["range"]
    targets = [e for e in ctx.enemies if reaches(rows, here[0], here[1], e["x"], e["y"], rng)]
    cands = ctx.candidates(ctx.steps())

    # 0. the zone: burning, or outside the next zone with its shrink due, walk in first (a finishing shot or one at
    # an avatar excepted)
    if not any(e["kind"] == "avatar" or e["hp"] <= s["attack"] for e in targets) or not ctx.in_zone(here):
        order = zone_walk(ctx, cands)
        if order is not None:
            return order

    # 1. kite: a shorter-ranged enemy can hit me where I stand, and a cell out of every enemy's reach exists;
    # unless one that threatens our avatar is in my reach and I can take the hits (the avatar comes first)
    menace = {e["id"] for e in ctx.avatar_threats()}
    guard = any(e["id"] in menace for e in targets) and me["hp"] > 2 * ctx.danger(here)
    mode = RANGED if rng >= 2 else "v7"
    if mode == "kite" and not guard:
        order = kite_back_off(ctx, cands, rng)
        if order is not None:
            return order
    if ctx.short_danger(here, rng) > 0 and not guard:
        safe = [c for c in cands if c != here and ctx.danger(c) == 0 and ctx.safe_zone_cell(c)]
        if safe:
            shelter = ball_shelter(ctx) if mode == "ball" else []

            def kite_key(c):
                shoot = any(reaches(rows, c[0], c[1], e["x"], e["y"], rng) for e in ctx.enemies)
                room = sum(ctx.passable((c[0] + dx, c[1] + dy)) for _, dx, dy in DIRS)
                cover = min((d2(c, g) for g in shelter), default=0)    # ball: back toward our melee and avatar
                return (not shoot, cover, -room, -min(d2(c, (e["x"], e["y"])) for e in ctx.armed))
            return move(cands[min(safe, key=kite_key)])

    # 2. shoot
    if targets:
        if me["hp"] <= ctx.danger(here) and not any(e["kind"] == "avatar" for e in targets):
            safe = [c for c in cands if c != here and ctx.danger(c) == 0 and ctx.safe_zone_cell(c)]
            if safe:
                av = ctx.avatar
                anchor = (av["x"], av["y"]) if av else here
                return move(cands[min(safe, key=lambda c: (d2(c, anchor), c))])
        plan = allocate(ctx)
        pick = plan.get(me["id"]) or min(targets, key=lambda e: (e["kind"] != "avatar", e["hp"], e["id"]))["id"]
        return {"attack": pick}

    def shoot_from(c, foes=None):
        return any(reaches(rows, c[0], c[1], e["x"], e["y"], rng) for e in (foes or ctx.enemies))

    # 3. our avatar is (about to be) under fire: go and shoot whoever threatens it, even into their reach
    protect = ctx.avatar_threats()
    if protect and me["energy"] > s["drain"] + s["action_drain"] and not wants_repair(ctx, me):
        dist = ctx.dist_from([(e["x"], e["y"]) for e in protect], cands)
        key = lambda c: (ctx.zone_bad(c) > 1, not shoot_from(c, protect), ctx.danger(c),
                         dist[c] if dist[c] is not None else 999, c != here)
        best = min(cands, key=key)
        if best == here:
            return hold(ctx, rng, s["speed"])
        return move(cands[best])

    # 4. upkeep (energy, repairs), unless an armed enemy is close and there is energy left to fight
    close = any(d2(here, (e["x"], e["y"])) <= (rng + 4) ** 2 for e in ctx.armed)
    order = upkeep(ctx, s, cands, combat=close and not wants_repair(ctx, me))
    if order is not None:
        return order

    # 5. enemies in sight: approach to the edge of their reach, or push in with local superiority
    if ctx.armed or ctx.enemies:
        foes = ctx.armed or ctx.enemies
        near = min(foes, key=lambda e: d2(here, (e["x"], e["y"])))
        centre = (near["x"], near["y"])
        ours, theirs = local_power(ctx, centre, rng + 6)
        bar = (1.0 if rng < 2 else 1.5) * ffa_bar(ctx)         # melee are the front line
        aggressive = (theirs == 0 or ours >= bar * theirs or ctx.zone_urgent()   # the zone forces the issue
                      or final_push(ctx, near["owner"]))
        av = ctx.avatar
        leash = rng + 8
        forced = ctx.zone_urgent() or final_push(ctx, near["owner"])
        if mode == "ball" and not forced:
            leash = BALL_LEASH                                 # ball: the shooters stay by the avatar
            if av and d2(here, (av["x"], av["y"])) > leash * leash:
                return follow(ctx, cands, s)
        if mode == "kite":
            pass                                               # kite: no leash, stand off at range wherever
        elif av and d2(here, (av["x"], av["y"])) > leash * leash and not aggressive:
            return follow(ctx, cands, s)
        goals = [(e["x"], e["y"]) for e in foes]
        dist = ctx.dist_from(goals, cands)
        options = [c for c in cands if ctx.safe_zone_cell(c) or c == here]
        if mode == "ball" and not forced:
            options = ball_options(ctx, options, foes, leash) or options
        if mode == "kite":
            aggressive = forced                                # kite: close in only to the edge of reach
        if aggressive:
            key = lambda c: (ctx.zone_bad(c), not shoot_from(c), ctx.danger(c), dist[c] if dist[c] is not None else 999,
                             c != here)
            best = min(options, key=key)
        else:
            if mode == "kite":                                 # same-range shooters: whoever shoots first
                safe = [c for c in options if ctx.short_danger(c, rng) == 0]
            else:
                safe = [c for c in options if ctx.danger(c) == 0]
            if not safe:
                best = here
            else:
                key = lambda c: (not shoot_from(c), dist[c] if dist[c] is not None else 999, c != here)
                best = min(safe, key=key)
        if best == here and memory["mode"] != "charge" and here in ctx.pads():
            off = [c for c in cands if c not in ctx.pads() and ctx.danger(c) == 0 and ctx.zone_bad(c) == 0]
            if off:                                            # do not hold the line on a charging spot
                best = min(off, key=lambda c: (not shoot_from(c), dist[c] if dist[c] is not None else 999))
        if best == here:
            return hold(ctx, rng, s["speed"])
        return move(cands[best])

    # 6. nobody in sight: in the final zone, hunt (last sightings, else floor out of sight); otherwise stay with the
    # avatar
    order = hunt(ctx, cands, s)
    if order is not None:
        return order
    return follow(ctx, cands, s)


def kite_back_off(ctx, cands, rng):
    """Kite mode (after experiments/kiting/kite/ranged.py's step 1): a shorter-ranged armed enemy that can act next
    turn is within its steps plus its reach (four-way steps) of this robot in walking distance: step to the cell
    farthest from all of them (capped at that margin plus one, then out of the zone's burn, least danger, a shot from
    there, room to keep backing off). None when no step gets farther (then the robot shoots)."""
    threats = [e for e in ctx.armed if ctx.stats(e["kind"])["range"] < rng]
    if not threats:
        return None
    margin = max(math.ceil(ctx.stats(e["kind"])["speed"]) + manhattan_reach(ctx.stats(e["kind"])["range"])
                 for e in threats)
    dist = ctx.dist_from([(e["x"], e["y"]) for e in threats], cands)
    here, rows = ctx.here, ctx.rows
    if dist[here] is None or dist[here] > margin:
        return None

    def key(c):
        d = dist[c] if dist[c] is not None else 99
        room = sum(ctx.passable((c[0] + dx, c[1] + dy)) for _, dx, dy in DIRS)
        shoot = any(reaches(rows, c[0], c[1], e["x"], e["y"], rng) for e in ctx.enemies)
        return (-min(d, margin + 1), ctx.zone_bad(c), ctx.danger(c), not shoot, -room, c != here)
    best = min(cands, key=key)
    if best == here or (dist[best] or 0) <= dist[here]:
        return None
    return move(cands[best])


def ball_shelter(ctx):
    """Ball mode: the cells of our armed melee robots and our avatar (where a ranged robot backs off to)."""
    out = [(u["x"], u["y"]) for u in ctx.units if u["kind"] != "avatar" and u["energy"]
           and ctx.kinds[u["kind"]]["attack"] > 0 and ctx.kinds[u["kind"]]["range"] < 2]
    if ctx.avatar:
        out.append((ctx.avatar["x"], ctx.avatar["y"]))
    return out


def ball_options(ctx, options, foes, leash):
    """Ball mode: the cells of `options` within `leash` of our avatar and no nearer to the enemy nearest them than our
    melee robot nearest to that enemy (the shooters stay behind the melee front)."""
    av = ctx.avatar
    melee = [(u["x"], u["y"]) for u in ctx.units if u["kind"] != "avatar" and u["energy"]
             and ctx.kinds[u["kind"]]["attack"] > 0 and ctx.kinds[u["kind"]]["range"] < 2]
    out = []
    for c in options:
        if av and d2(c, (av["x"], av["y"])) > leash * leash:
            continue
        if melee:
            f = min(((e["x"], e["y"]) for e in foes), key=lambda f: d2(c, f))
            if d2(c, f) < min(d2(m, f) for m in melee):
                continue
        out.append(c)
    return out


def hunt(ctx, cands, s):
    """Final zone, nobody in sight: walk to where an enemy we outweigh was last seen, or, with no sighting at all, to
    the nearest floor cell of the zone that no unit sees now (a player hiding behind a corner otherwise waits out
    max_turns)."""
    z = ctx.zone
    if z["state"] != "final" or ctx.me["energy"] <= (s["drain"] + s["action_drain"]) * 30:
        return None
    turn = ctx.obs["turn"]
    seen = [(x, y, o) for x, y, t, kind, hp, o in ctx.memory["seen"].values() if turn - t <= 60]
    if seen:
        goals = [(x, y) for x, y, o in seen if final_push(ctx, o)]
    else:
        area, view = z["current"], ctx.obs["view"]
        goals = [(x, y) for y in range(area["y0"], area["y1"] + 1) for x in range(area["x0"], area["x1"] + 1)
                 if view[y][x] == " " and ctx.rows[y][x] != "#"]
    if not goals:
        return None
    dist = ctx.dist_from(goals, cands)
    here = ctx.here
    best = min(cands, key=lambda c: (ctx.zone_bad(c), ctx.danger(c), dist[c] if dist[c] is not None else 999,
                                     c != here))
    return move(cands[best]) if best != here else None


def hold(ctx, rng, _speed):
    """Stay and queue an attack on the enemy most likely to step into reach (a miss costs no action energy); nothing
    when unarmed."""
    here = ctx.here
    if ctx.kinds.get(ctx.me["kind"], {}).get("attack", 0) <= 0:
        return {}
    near = [e for e in ctx.enemies if d2(here, (e["x"], e["y"])) <= (rng + 3) ** 2]
    if near:
        e = min(near, key=lambda e: (d2(here, (e["x"], e["y"])), e["id"]))
        return {"attack": e["id"]}
    if ctx.enemies:
        e = min(ctx.enemies, key=lambda e: (d2(here, (e["x"], e["y"])), e["id"]))
        return {"attack": e["id"]}
    return {}


def upkeep(ctx, s, cands, combat=False):
    """Charging and repairs: an order, or None. `combat`: an armed enemy is close, so only go when the energy left
    is about what the walk to a charger takes."""
    me, memory = ctx.me, ctx.memory
    here = ctx.here
    chargers = ctx.ok_chargers()
    if ctx.zone_urgent():
        nxt = ctx.zone["next"] or ctx.zone["current"]
        gap = max(nxt["x0"] - here[0], 0, here[0] - nxt["x1"]) + max(nxt["y0"] - here[1], 0, here[1] - nxt["y1"])
        if me["energy"] > (s["drain"] + s["action_drain"]) * (2 * gap + 10):
            return None                                        # walk in with the others first
        # not enough energy to walk in: charge first, at any charger still inside the zone
        chargers = [c for c in ctx.memory["chargers"] if ctx.in_zone(c)]
    av = ctx.avatar

    def pads(chargers):
        out = []
        for c in chargers:
            for _, dx, dy in DIRS + (("", 0, 0),):
                g = (c[0] + dx, c[1] + dy)
                if ctx.passable(g) and (g not in ctx.occupied or g == here):
                    out.append(g)
        return out
    goals = pads(chargers)
    rate = ctx.rules["charger"]["rate"]
    cost = s["drain"] + s["action_drain"]
    if av is not None and chargers:
        home, kind = choose_home(ctx, (av["x"], av["y"]))
        if kind == "charger":                                  # charge where the team is going anyway, if room
            near = pads([c for c in chargers if abs(c[0] - home[0]) + abs(c[1] - home[1]) <= 6])
            if near:
                d = ctx.dist_from(near, {here: []}, known=True)[here]
                if d is not None and me["energy"] > cost * (d + 10):   # and if the energy lasts the walk
                    goals = near
    # energy
    top = max_energy(ctx, me)
    if chargers and top > 0 and (goals or any(
            abs(c[0] - here[0]) + abs(c[1] - here[1]) <= 1 for c in chargers)):
        dist = ctx.dist_from(goals, cands, known=True)           # over seen floor: no detours through the unknown
        if all(v is None for v in dist.values()):
            dist = ctx.dist_from(goals, cands)
        walk = dist[here] if dist[here] is not None else 999
        if any(abs(c[0] - here[0]) + abs(c[1] - here[1]) <= 1 for c in chargers):
            walk = 0
        # go when the walk there (over seen floor) plus a margin is all the energy left; top up on the way when a
        # charger is close and nothing is in sight
        if combat:
            low = walk < 999 and me["energy"] <= cost * (walk + 8)
        else:
            low = walk < 999 and (me["energy"] <= cost * (walk + 25) or (
                walk <= NEAR_CHARGER and me["energy"] <= top - 2 * rate and not ctx.enemies))
        charging = memory["mode"] == "charge"
        if (low or charging) and me["energy"] + rate <= top:
            memory["mode"] = "charge"
            beside = [c for c in chargers if abs(c[0] - here[0]) + abs(c[1] - here[1]) <= 1]
            if beside:
                return {"charge": True}
            if goals:
                best = min(cands, key=lambda c: (ctx.zone_bad(c), ctx.danger(c), dist[c] if dist[c] is not None else 999))
                if best != here:
                    return move(cands[best])
                return hold(ctx, s["range"], s["speed"])
        elif memory["mode"] == "charge":
            memory["mode"] = None
    # repair
    if av and wants_repair(ctx, me):
        if abs(av["x"] - here[0]) + abs(av["y"] - here[1]) == 1:
            return hold(ctx, s["range"], s["speed"])
        goals = [(av["x"] + dx, av["y"] + dy) for _, dx, dy in DIRS]
        goals = [g for g in goals if ctx.passable(g) and g not in ctx.occupied]
        if goals:
            dist = ctx.dist_from(goals, cands)
            best = min(cands, key=lambda c: (ctx.zone_bad(c), ctx.danger(c), dist[c] if dist[c] is not None else 999))
            if best != here:
                return move(cands[best])
        return {}
    if av and abs(av["x"] - here[0]) + abs(av["y"] - here[1]) == 1 and can_take_repair(ctx, me) \
            and av.get("repair") and av["repair"]["robot"] == me["id"]:
        return {}                                              # being repaired: do not move
    return None


def follow(ctx, cands, s):
    """Stay within a few steps of the avatar, inside the zone."""
    here = ctx.here
    av = ctx.avatar
    if av is None:
        goal = [(x, y) for x, y in [centre_floor(ctx, ctx.target)]]
        dist = ctx.dist_from(goal, cands)
        best = min(cands, key=lambda c: (ctx.danger(c), dist[c] if dist[c] is not None else 999, c != here))
        return move(cands[best]) if best != here else {}
    a = (av["x"], av["y"])
    radius = 2 + len(ctx.units) // 3
    home, kind = choose_home(ctx, a)
    leash = max(radius, s["range"] + 3)
    urgent = ctx.zone_urgent()
    if kind in ("explore", "stay") and not urgent and not (home is not None and escorting(ctx, a)):
        leash = max(leash, FAR_LEASH)                          # the avatar is looking around: do not trail it
    elif home is not None and abs(home[0] - a[0]) + abs(home[1] - a[1]) > radius:
        a = home                                               # the avatar is on its way: go ahead, out of its path
    # stay put (moving costs energy) until the anchor is beyond the leash, then come back within `radius`;
    # keep off the four cells beside the avatar (they are for repairs, and a ring of robots walls the avatar in)
    far = d2(here, a) > (radius if ctx.memory.get("regroup") else leash) ** 2
    ctx.memory["regroup"] = far
    pads = ctx.pads()
    if not far and 2 <= abs(a[0] - here[0]) + abs(a[1] - here[1]) and not urgent and here not in pads:
        return hold(ctx, s["range"], s["speed"])
    dist = ctx.dist_from([a], cands)

    def key(c):
        d = dist[c] if dist[c] is not None else 999
        # keep off the cells on and beside chargers too: they are for robots that are charging
        return (ctx.zone_bad(c), ctx.danger(c), d <= 1, c in pads, max(0, d - radius), c != here)
    best = min(cands, key=key)
    return move(cands[best]) if best != here else hold(ctx, s["range"], s["speed"])


def centre_floor(ctx, area):
    cx, cy = (area["x0"] + area["x1"]) // 2, (area["y0"] + area["y1"]) // 2
    i = bfs_find(ctx.wall, ctx.w, ctx.idx((cx, cy)) if ctx.passable((cx, cy)) else ctx.idx(ctx.here),
                 lambda i: ctx.rows[i // ctx.w][i % ctx.w] in ".C")
    return ctx.cell(i) if i is not None else ctx.here


# ---------------------------------------------------------------- melee: walk-and-hit, the dash


def target_key(ctx, e, attack):
    """Who a striker prefers: avatars, then a kill this hit, then shooters, then lowest hp."""
    es = ctx.stats(e["kind"])
    return (e["kind"] != "avatar", e["hp"] > attack, harmless(ctx, e), es["range"] < 2 and not e.get("stunned"),
            e["hp"], e["id"])


def brawler(ctx):
    """A strike this turn if one lands: walk (up to this turn's steps) then hit, or dash through an enemy. None
    otherwise (the fighter logic then holds, approaches, charges, gets repaired)."""
    me = ctx.me
    s = ctx.kinds[me["kind"]]
    here, rows = ctx.here, ctx.rows
    r, attack = s["range"], s["attack"]
    hurt = wants_repair(ctx, me)
    cands = ctx.candidates(ctx.steps()) if s.get("move_and_attack") else {here: []}
    best = None
    for c, path in cands.items():
        if ctx.zone_bad(c) > 1:
            continue
        for e in ctx.enemies:
            if reaches(rows, c[0], c[1], e["x"], e["y"], r):
                k = (target_key(ctx, e, attack), ctx.danger(c), len(path))
                if best is None or k < best[0]:
                    best = (k, e, path)
    walk = None
    if best is not None and (not hurt or best[1]["hp"] <= attack or best[1]["kind"] == "avatar"):
        walk = best
    dash = dash_plan(ctx, s, hurt)
    if dash is not None:
        key, aim, prey = dash
        use = walk is None
        if not use:
            target = walk[1]
            # a walk-and-hit only lands if the target stays in reach; the dash resolves before anyone walks, so it
            # cannot miss: spend it on a better target, or on the same one when that one may step away (a
            # shooter or an avatar that is not stunned)
            fleeing = not (target.get("stunned") or target["stopped"]) and (
                target["kind"] == "avatar" or ctx.stats(target["kind"])["range"] >= 2)
            use = key[0] < walk[0][0] or (prey["id"] == target["id"] and fleeing)
        if use:
            return {"blink": [aim[0], aim[1]]}
    if walk is not None:
        order = {"attack": walk[1]["id"]}
        if walk[2]:
            order["move"] = walk[2]
        return order
    return None


def dash_plan(ctx, s, hurt):
    """(key, cell to aim at, struck enemy) of the best dash, or None. Every known floor cell within the dash's range and
    line of sight is a possible aim; its path (sight.line_cells) strikes the first visible enemy on it and lands on
    the target, or on the last free cell walking back. So aiming at an enemy's cell strikes it and lands just short,
    and a path through two enemies strikes the nearer one: the aims are judged by the enemy actually struck, then by
    the landing cell (its danger, beside the struck enemy for the follow-up, short)."""
    b = s.get("blink")
    me = ctx.me
    if not b or me.get("blink_ready_in", 1) != 0:
        return None
    if me["energy"] < b["energy"] + (s["drain"] + s["action_drain"]) * DASH_RESERVE:
        return None
    reach = b["range"]
    here = ctx.here
    if not any(d2(here, (e["x"], e["y"])) <= reach * reach for e in ctx.enemies):
        return None
    attack = s["attack"]
    rows, w, h = ctx.rows, ctx.w, ctx.h
    at = {(e["x"], e["y"]): e for e in ctx.enemies}
    occupied = ctx.occupied
    worth = {}

    def allowed(e):
        if e["id"] not in worth:
            if e["kind"] == "avatar" or e["hp"] <= attack:
                ok = True
            elif hurt:
                ok = False
            else:
                ours, theirs = local_power(ctx, (e["x"], e["y"]), 6)
                ok = e.get("stunned") or e["hp"] <= 2 * attack or ours >= theirs * ffa_bar(ctx)
            worth[e["id"]] = ok                            # do not dash alone into a stronger crowd
        return worth[e["id"]]
    rr = int(reach)
    options = []
    for dx in range(-rr, rr + 1):
        for dy in range(-rr, rr + 1):
            if (dx == 0 and dy == 0) or dx * dx + dy * dy > reach * reach:
                continue
            x, y = here[0] + dx, here[1] + dy
            if not (0 < x < w - 1 and 0 < y < h - 1) or rows[y][x] not in ".C":
                continue
            path = ray(rows, here[0], here[1], x, y)
            if not path:
                continue
            prey = next((at[c] for c in path if c in at), None)
            if prey is None or not allowed(prey):
                continue
            spot = next((c for c in reversed(path) if c not in occupied), None)
            if spot is None or ctx.zone_bad(spot) > 1:
                continue
            options.append((target_key(ctx, prey, attack), (x, y), spot, prey))
    if not options:
        return None
    top = min(o[0] for o in options)
    best = None
    for key, aim, spot, prey in options:
        if key != top:
            continue
        danger = ctx.danger(spot)
        if danger >= me["hp"] and prey["kind"] != "avatar":
            continue                                       # would land where it dies, for less than an avatar
        beside = abs(spot[0] - prey["x"]) + abs(spot[1] - prey["y"]) == 1
        k = (key, ctx.zone_bad(spot), danger, not beside, d2(here, spot), aim)
        if best is None or k < best[0]:
            best = (k, aim, prey)
    return best


# ---------------------------------------------------------------- scouts


def pulse_worth(ctx, e):
    """What stunning enemy `e` with a pulse ordered now is worth (0: it would not be stunned or does not matter):
    an avatar 3 (our fighters catch it), an armed robot 2, a pulsing scout 1. Stunned, immune (a stun ended within
    `stun_immunity` turns; tracked in `remember`) and stopped units are worth 0."""
    if e.get("stunned") or e["stopped"]:
        return 0
    if ctx.memory.get("immune", {}).get(e["id"], -1) > ctx.obs["turn"] + 1:
        return 0
    if e["kind"] == "avatar":
        return 3
    es = ctx.stats(e["kind"])
    if es["attack"] > 0:
        return 2
    return 1 if es.get("pulse") else 0


def pulse_value(ctx, cell, radius):
    rows = ctx.rows
    return sum(pulse_worth(ctx, e) for e in ctx.enemies if reaches(rows, cell[0], cell[1], e["x"], e["y"], radius))


def incoming_value(ctx, radius):
    """What the pulse would stun among armed enemies outside the radius now that closed in on this scout since last
    turn and are within the radius plus their steps (melee walking into our line end there after their move)."""
    here, prev, rows = ctx.here, ctx.memory.get("prev", {}), ctx.rows
    v = 0
    for e in ctx.armed:
        cell = (e["x"], e["y"])
        if reaches(rows, here[0], here[1], cell[0], cell[1], radius) or e["id"] not in prev:
            continue
        reach = radius + math.ceil(ctx.stats(e["kind"])["speed"])
        if d2(prev[e["id"]], here) > d2(cell, here) and reaches(rows, here[0], here[1], cell[0], cell[1], reach):
            v += pulse_worth(ctx, e)
    return v


def pulse_now(ctx, p):
    """Pulse where the scout stands this turn: ready, the energy for it, and something worth stunning in reach (or,
    with INCOMING, closing in to it)."""
    me = ctx.me
    if not p or me.get("pulse_ready_in", 1) != 0 or me["energy"] < p["energy"]:
        return False
    v = pulse_value(ctx, ctx.here, p["radius"])
    return v >= 2 or (INCOMING and v + incoming_value(ctx, p["radius"]) >= 2)


def fight_on(ctx):
    """Our armed robots and armed enemies are about to meet (an enemy could reach one of ours after one more move),
    or our avatar is threatened."""
    if ctx.avatar_threats():
        return True
    ours = [(u["x"], u["y"]) for u in ctx.units
            if u["kind"] != "avatar" and u["energy"] and ctx.kinds[u["kind"]]["attack"] > 0]
    return any(d2(c, (e["x"], e["y"])) <= (ctx.next_reach(e) + 1) ** 2 for e in ctx.armed_all for c in ours)


def pulse_plan(ctx, s, cands):
    """The scout's pulse: an order, or None. Pulse where it stands when something worth stunning is in reach (an
    armed enemy, an avatar); with the pulse ready and a fight on, step to the cell that puts the most of them in
    reach next turn, if it can take that cell's hits twice (the step and the pulse turn); otherwise wait near our
    front line out of reach, so that enemies that engage walk into the radius."""
    p = s.get("pulse")
    me = ctx.me
    if not p or me["energy"] < p["energy"] + PULSE_RESERVE:
        return None
    radius = p["radius"]
    here = ctx.here
    ready = me.get("pulse_ready_in", 1) == 0
    if not ctx.enemies or me.get("pulse_ready_in", 1) > 2 or ctx.zone_urgent():
        return None
    if ready and fight_on(ctx):
        best = None
        for c in cands:
            if c == here or ctx.zone_bad(c) > 0:
                continue
            v = pulse_value(ctx, c, radius)
            if v < 2:
                continue
            danger = ctx.danger(c)
            if STEP_IN_TURNS * danger >= me["hp"]:
                continue
            k = (-v, danger, len(cands[c]))
            if best is None or k < best[0]:
                best = (k, c)
        if best is not None:
            return move(cands[best[1]])
    # wait just out of reach behind the robot of ours nearest to the enemy (enemies that engage come to us)
    fighters = [u for u in ctx.units if u["kind"] != "avatar" and u["energy"] and ctx.kinds[u["kind"]]["attack"] > 0]
    foes = ctx.armed_all or ctx.enemies
    if not fighters or not foes:
        return None
    front = min(fighters, key=lambda u: (min(d2((u["x"], u["y"]), (e["x"], e["y"])) for e in foes), u["slot"]))
    anchor = (front["x"], front["y"])
    safe = [c for c in cands if ctx.danger(c) == 0 and ctx.safe_zone_cell(c)]
    if not safe:
        return None
    dist = ctx.dist_from([anchor], {c: None for c in safe})
    # v9: wait behind our front fighter, not between it and the enemy (v7's scout could stand in a doorway and keep
    # our robots from reaching an enemy that was shooting our avatar)
    foe = min(foes, key=lambda e: d2(anchor, (e["x"], e["y"])))
    fc = (foe["x"], foe["y"])
    front_d = d2(anchor, fc)

    best = min(safe, key=lambda c: (max(0, (dist[c] if dist[c] is not None else 999) - WAIT_GAP),
                                    SCOUT_BEHIND and d2(c, fc) < front_d, c != here))
    return move(cands[best]) if best != here else {}


def scout(ctx):
    me = ctx.me
    s = ctx.kinds[me["kind"]]
    here = ctx.here
    cands = ctx.candidates(ctx.steps())
    p = s.get("pulse")
    if pulse_now(ctx, p):
        return {"pulse": True}                                 # before any upkeep: the stun is worth more
    order = upkeep(ctx, s, cands)
    if order is not None:
        return order
    order = pulse_plan(ctx, s, cands)
    if order is not None:
        return order
    safe = [c for c in cands if ctx.danger(c) == 0 and ctx.safe_zone_cell(c)] or [here]
    if ctx.armed_all:
        # keep watch: just outside every enemy's reach plus a step, as close as that allows (stunned ones too: they
        # act again the turn after)
        def key(c):
            gap = min(d2(c, (e["x"], e["y"])) - (ctx.next_reach(e) + 1) ** 2 for e in ctx.armed_all)
            return (gap < 0, abs(gap), c != here)
        return move(cands[min(safe, key=key)])
    # explore the unknown inside the zone's target, else stay near the avatar
    t = ctx.target
    w = ctx.w
    rows = ctx.rows

    def unknown(i):
        x, y = i % w, i // w
        return rows[y][x] == " " and t["x0"] <= x <= t["x1"] and t["y0"] <= y <= t["y1"]
    goal = bfs_find(ctx.wall, w, ctx.idx(here), unknown, limit=40)
    if goal is not None:
        dist = ctx.dist_from([ctx.cell(goal)], cands)
        best = min(safe, key=lambda c: (dist[c] if dist[c] is not None else 999, c != here))
        return move(cands[best])
    return follow(ctx, {c: cands[c] for c in safe}, s)


# ---------------------------------------------------------------- the avatar


def avatar(ctx):
    me, memory = ctx.me, ctx.memory
    a = ctx.rules["avatar"]
    here = ctx.here
    cands = ctx.candidates(ctx.steps())
    danger_here = ctx.danger(here)
    robots = [u for u in ctx.units if u["kind"] != "avatar"]

    ctx.why = 1
    # 1. out of reach first
    if danger_here > 0 or ctx.threat_next(here) > 0 or (ctx.armed_all and ctx.stun_risk(here)):
        options = list(cands)
        foes = ctx.armed_all or ctx.enemies
        flee = ctx.dist_from([(e["x"], e["y"]) for e in foes], cands) if foes else {c: 0 for c in cands}

        guards = [(u["x"], u["y"]) for u in robots if u["energy"] and ctx.kinds[u["kind"]]["attack"] > 0]
        burn = ctx.zone["damage"]
        home0, _ = choose_home(ctx)
        urgent0 = ctx.zone_urgent() or not ctx.in_zone(here)
        hd = ctx.dist_from([home0], cands) if home0 is not None and urgent0 else {}

        def key(c):
            # the zone's burn counts like a hit; with the zone due, toward home; then toward our fighters (fleeing
            # alone from faster units ends badly)
            near = min((abs(c[0] - g[0]) + abs(c[1] - g[1]) for g in guards), default=0) // 3
            return (ctx.danger(c) + (burn if ctx.zone_bad(c) > 1 else 0), ctx.threat_next(c),
                    ctx.stun_risk(c) if ctx.armed_all else 0, ctx.zone_bad(c),
                    (hd.get(c) if hd.get(c) is not None else 999) if hd else 0, near, -(flee[c] or 0), -min((d2(c, (e["x"], e["y"])) for e in foes), default=0),
                    c != here)
        best = min(options, key=key)
        if best != here and key(best) < key(here):
            return move(cands[best])
        if danger_here > 0:
            beside = [e for e in ctx.enemies if reaches(ctx.rows, here[0], here[1], e["x"], e["y"], a["range"])]
            if beside and a["attack"] > 0:
                return {"attack": min(beside, key=lambda e: (e["kind"] != "avatar", e["hp"], e["id"]))["id"]}

    ctx.why = 2
    # 2. repair a robot beside me (keep going with the one under way); top-ups only once home
    home, kind = choose_home(ctx)
    at_home = home is None or home == here
    beside = [u for u in robots if abs(u["x"] - here[0]) + abs(u["y"] - here[1]) == 1
              and (wants_repair(ctx, u) or (at_home and can_take_repair(ctx, u)))]
    urgent = ctx.zone_urgent()
    # a stopped robot that the zone leaves time for is worth rescuing even when the avatar should be walking in
    rescue = lambda u: u["energy"] == 0 and not ctx.zone_urgent((u["x"], u["y"])) and ctx.in_zone(here)
    if urgent:
        beside = [u for u in beside if rescue(u)]
    if beside and danger_here == 0:
        under = me.get("repair")
        cont = [u for u in beside if under and u["id"] == under["robot"]]
        if cont:
            return {"repair": cont[0]["id"]}
        pick = min(beside, key=lambda u: (u["energy"] != 0, not wants_repair(ctx, u),
                                          u["hp"] / max(1, max_hp(ctx, u)), u["energy"], u["id"]))
        return {"repair": pick["id"]}

    ctx.why = 3
    # 3. walk to a robot that needs a repair (a stopped one cannot come; a hurt one may not dare to)
    stopped = [u for u in robots if wants_repair(ctx, u) and not ctx.zone_urgent((u["x"], u["y"]))
               and ctx.danger((u["x"], u["y"])) == 0]
    if urgent:
        stopped = [u for u in stopped if rescue(u)]           # as in 2., or it walks back and forth (v5 fix)
    if stopped:
        goals = [(u["x"] + dx, u["y"] + dy) for u in stopped for _, dx, dy in DIRS]
        goals = [g for g in goals if ctx.passable(g) and (g not in ctx.occupied or g == here)]
        if goals and here not in goals:
            dist = ctx.dist_from(goals, cands)
            options = [c for c in cands if dist[c] is not None]
            if options:
                best = min(options, key=lambda c: (ctx.zone_bad(c), ctx.danger(c), ctx.threat_next(c), dist[c]))
                if best != here:
                    return move(cands[best])
    coming = [u for u in robots if wants_repair(ctx, u) and u["energy"] != 0]
    if coming and not urgent and ctx.safe_zone_cell(here) and (home is None or ctx.in_zone(here, ctx.target)):
        return {}

    ctx.why = 4
    # 4. go home; v9: burning, or outside the next zone with its shrink due, first the fastest way into the zone's
    # target (v7 walked the shortest way home, which could run along outside the zone)
    order = zone_walk(ctx, cands)
    if order is not None:
        return order
    if home is None or home == here:
        return {}
    escorts = [u for u in robots if u["energy"] and ctx.kinds[u["kind"]]["attack"] > 0]
    # v9: the way home inside the current zone when there is one (v7 took the shortest way, and when that left the
    # zone it waited on the zone's edge for the shrink, never taking a longer way in)
    dist = ctx.dist_from([home], list(cands) + [(u["x"], u["y"]) for u in escorts], inside=ctx.in_zone(here))
    if dist[here] is None:
        dist = ctx.dist_from([home], list(cands) + [(u["x"], u["y"]) for u in escorts])
    options = [c for c in cands if dist[c] is not None]
    if not options:
        return {}
    # escorted travel: with enemies seen near lately, walk on only behind a robot (unless the zone is burning here)
    if escorting(ctx, here) and escorts and ctx.zone_bad(here) == 0 and dist[here] is not None:
        ahead = any(dist[(u["x"], u["y"])] is not None and dist[(u["x"], u["y"])] < dist[here] - 1 for u in escorts)
        if not ahead:
            return {}

    def key(c):
        return (ctx.zone_bad(c), ctx.danger(c), ctx.threat_next(c), dist[c], c != here)
    best = min(options, key=key)
    if best == here:
        memory["stuck"] += 1
        others = [c for c in options if c != here and ctx.zone_bad(c) == 0 and ctx.danger(c) == 0]
        if memory["stuck"] >= 3 and others:                    # blocked in: sidestep and try again
            best = min(others, key=key)
    else:
        memory["stuck"] = 0
    return move(cands[best]) if best != here else {}


def choose_home(ctx, here=None):
    """(cell, kind): where the avatar standing on `here` (default this unit's cell) wants to go, and why.
    kind "charger": beside a known charger inside the zone's target (with a margin; before the first announcement,
    one within a short walk); "explore": the nearest unknown cell there, looking for a charger (the avatar walks for
    free, robots do not follow it around); "zone": the nearest cell inside the target; "stay": nothing to do (cell
    None). Robots compute it too, from the same shared view, to go ahead of the avatar instead of trailing it."""
    z = ctx.zone
    here = here or ctx.here
    pre = z["next"] is None and z["state"] != "final"
    area = z["current"] if pre else (z["next"] or z["current"])
    width, height = area["x1"] - area["x0"] + 1, area["y1"] - area["y0"] + 1
    margin = 1 if pre else max(0, min(3, (min(width, height) - 1) // 4))
    rows, w = ctx.rows, ctx.w
    spots = set()
    for c in ctx.memory["chargers"]:
        if ctx.in_zone(c, area, min(1, margin)):
            for dx, dy in ((2, 0), (-2, 0), (0, 2), (0, -2), (1, 1), (1, -1), (-1, 1), (-1, -1)):
                g = (c[0] + dx, c[1] + dy)                     # two steps off: the charging spots stay free
                if ctx.passable(g) and g not in ctx.pads() and ctx.in_zone(g, area):   # the spot too (v5 fix)
                    spots.add(ctx.idx(g))
    if ctx.idx(here) in spots:
        return here, "charger"
    if spots:
        i = bfs_find(ctx.wall, w, ctx.idx(here), lambda i: i in spots, limit=PRE_WALK if pre else 10 ** 9)
        if i is not None:
            return ctx.cell(i), "charger"
    x0, y0, x1, y1 = area["x0"] + margin, area["y0"] + margin, area["x1"] - margin, area["y1"] - margin
    i = bfs_find(ctx.wall, w, ctx.idx(here),
                 lambda i: x0 <= i % w <= x1 and y0 <= i // w <= y1 and rows[i // w][i % w] == " ",
                 limit=PRE_EXPLORE if pre else 10 ** 9)
    if i is not None:
        return ctx.cell(i), "explore"
    if pre:
        return None, "stay"
    if x0 <= here[0] <= x1 and y0 <= here[1] <= y1:
        return here, "zone"
    i = bfs_find(ctx.wall, w, ctx.idx(here), lambda i: x0 <= i % w <= x1 and y0 <= i // w <= y1)
    return (ctx.cell(i), "zone") if i is not None else (None, "stay")


# ---------------------------------------------------------------- entry point


def step(obs, memory):
    if memory is None:
        memory = new_memory(obs)
    remember(memory, obs)
    me = next(u for u in obs["units"] if u["id"] == obs["me"])
    if me.get("stunned"):
        return {}, memory                                      # stunned: this turn's orders are void anyway
    ctx = Ctx(obs, memory)
    if me["kind"] == "avatar":
        order = avatar(ctx)
    elif me["energy"] == 0:
        order = {}
    elif ctx.kinds[me["kind"]]["attack"] <= 0:
        order = scout(ctx)
    elif ctx.kinds[me["kind"]].get("move_and_attack") or ctx.kinds[me["kind"]].get("blink"):
        order = brawler(ctx) or fighter(ctx)
    else:
        order = fighter(ctx)
    if TRACE and TRACE[0] <= obs["turn"] <= TRACE[1]:
        home = choose_home(ctx)
        print(obs["turn"], ctx.here, me["hp"], order, getattr(ctx, "why", None), "danger", ctx.danger(ctx.here), "next", ctx.threat_next(ctx.here),
              "home", home, "urgent", ctx.zone_urgent(), "escort", escorting(ctx, ctx.here), "zbad",
              ctx.zone_bad(ctx.here), "armed", [(e["id"], e["x"], e["y"]) for e in ctx.armed][:4])
    return order, memory
