"""The safe zone: an axis-aligned rectangle that shrinks in phases, timed by walking distance (standard library only).

The rectangle, the first zone and the drawing of each phase's next zone (`draw_next`) come from ai-rpg
`simulations/dungeon/zone.py` at commit 84fb0549 (decision 0079 there). The timing is dungeon-lab's own (user decision
2026-10-18, v0.3.1: "缩圈按走路距离算：等待 = 离下一圈最远的步数 × 余量系数，边按固定速度收，最多回合数只当兆底"); it
replaces ai-rpg's fractions of the match's length. Here a "turn" is one turn of the match.

A rectangle is `{"x0", "y0", "x1", "y1"}`, inclusive cells: a cell is inside when `x0 <= x <= x1` and `y0 <= y <= y1`.
The first zone is the bounding box of the map's floor (`floor_box`), so at the start every floor cell is inside.

Phases (all numbers are the rules' `zone`, test values):

- The first phase is announced at turn `first_announce`; each later one `pause` turns after the one before has shrunk.
  `phases` phases in all; after the last the zone stays as it is ("final").
- Announcing draws the next zone inside the current one (`draw_next`, below) and fixes the wait: `walk` is the largest
  number of steps a speed-1 unit standing on any floor cell of the current zone needs to reach the nearest floor cell
  of the next zone (`walk_to_next`: along floor inside the current zone where that is possible, else along any floor);
  the zone starts shrinking `ceil(walk * wait_margin) + wait_buffer` turns after the announcement. So a unit that walks
  straight in when the phase is announced is inside before any edge moves.
- Shrinking: each edge moves one cell inward every `edge_period` turns (the first move `edge_period` turns after the
  shrink starts) until it reaches the next zone's edge; edges with less way to go stop sooner. The phase ends when every
  edge has arrived.

A phase's next zone (`draw_next`) is `size` times the current zone's width and height (rounded up, at least
`min_width` × `min_height`, at most the current zone), placed inside the current zone at a position drawn from
`random.Random("dungeon-zone/<seed>/<phase>")` (never Python's `hash()`): not necessarily centred. A position is kept
when the rectangle holds at least `min_floor` floor cells and its floor is four-way connected inside the rectangle;
after `DRAWS` random positions every position is tried (one of the good ones drawn), then larger sizes up to the
current zone; when none passes the zone stays as it is for that phase.

Chargers in the zone (v0.10, user decision 2026-10-22: "抽安全区时要求圈内至少有若干个可用的桩"): `min_chargers` is
one number per phase; phase k's next zone must also hold at least `min_chargers[k - 1]` usable chargers. A charger is
usable from a zone when its cell or one of its four neighbours is a floor cell inside the zone, so a robot can stand
there inside the zone and charge (the engine charges a robot on or four-way beside a charger). The random positions
must meet it too; when none of them does, every position of the wanted size that passes the floor test is tried and
one meeting the minimum is drawn, and when no position meets it, one of those with the most usable chargers (the
minimum is relaxed for that phase; the size never grows for chargers). Absent, empty or 0, nothing changes: the draws
are exactly v0.8's. The engine records each draw's usable chargers and minimum in the replay (`zone_next` events).

The zone state (`initial_zone`): `seed`, `rect` (the zone in force), `from` (the zone the phase in progress shrinks
from), `next` (that phase's target, None when no phase is in progress), `phase` (the number of the latest phase
announced, 0 before the first), `announce` (the turn the next phase is announced; None while one is in progress or
when none is left), `walk`, `shrink_start` and `shrink_end` (of the phase in progress). Everything is decided from the
map, the seed and the turn, so a match replays exactly. The damage outside (`damage`) grows by `damage_step` with each
phase announced.

Sudden death (v0.4, user decision 2026-10-18; off when `sudden_death_after` is null): `sudden_death_after` turns after
the last phase has finished shrinking (`final_at`), every unit, inside the zone or not, takes the final phase's damage
x 2 every turn, doubling again every `sudden_death_every` turns (`sudden_death`). Since everyone can stand inside the
final zone, the damage must reach inside too, or it would change nothing.
"""
from __future__ import annotations

import math
import random
from collections import deque

RECT_KEYS = ("x0", "y0", "x1", "y1")
# Random positions tried for a phase's next zone before every position is tried (`draw_next`).
DRAWS = 32
STEPS = ((1, 0), (-1, 0), (0, 1), (0, -1))


def rect(x0: int, y0: int, x1: int, y1: int) -> dict:
    return {"x0": int(x0), "y0": int(y0), "x1": int(x1), "y1": int(y1)}


def inside(area: dict, cell) -> bool:
    return area["x0"] <= cell[0] <= area["x1"] and area["y0"] <= cell[1] <= area["y1"]


def floor_box(rows: list[str]) -> dict:
    """The bounding box of every floor cell (`.`); the whole map when it has none."""
    cells = [(x, y) for y, row in enumerate(rows) for x, ch in enumerate(row) if ch == "."]
    if not cells:
        return rect(0, 0, max(0, max((len(row) for row in rows), default=1) - 1), max(0, len(rows) - 1))
    xs, ys = [x for x, _ in cells], [y for _, y in cells]
    return rect(min(xs), min(ys), max(xs), max(ys))


def initial_zone(rows: list[str], rules: dict, seed: int) -> dict:
    """The zone state of a new match on this map: the floor's bounding box, the first phase due at
    `first_announce` (none when `phases` is 0)."""
    return {"seed": int(seed), "rect": floor_box(rows), "from": None, "next": None, "phase": 0,
            "announce": int(rules.get("first_announce") or 0) if int(rules.get("phases") or 0) > 0 else None,
            "walk": None, "shrink_start": None, "shrink_end": None, "final_at": None}


def _fraction(rules: dict, key: str) -> float:
    value = float(rules.get(key) or 0.0)
    return min(1.0, max(0.0, value)) if math.isfinite(value) else 0.0


def damage(rules: dict, phase: int) -> int:
    """The damage per turn outside the zone during `phase` (phase 0, before the first, counts as the first)."""
    return max(0, int(rules.get("damage") or 0) + int(rules.get("damage_step") or 0) * (max(1, phase) - 1))


def _good(rows: list[str], cand: dict, need: int) -> bool:
    """`cand` holds at least `need` floor cells and its floor is four-way connected inside it."""
    cells = {(x, y) for y in range(cand["y0"], cand["y1"] + 1) if 0 <= y < len(rows)
             for x in range(cand["x0"], cand["x1"] + 1) if 0 <= x < len(rows[y]) and rows[y][x] == "."}
    if len(cells) < need or not cells:
        return False
    start = min(cells, key=lambda c: (c[1], c[0]))
    seen, queue = {start}, deque([start])
    while queue:
        x, y = queue.popleft()
        for there in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if there in cells and there not in seen:
                seen.add(there)
                queue.append(there)
    return len(seen) == len(cells)


def _side(length: int, size: float, least: int) -> int:
    return min(length, max(1, int(least), math.ceil(round(length * size, 6))))


def min_chargers(rules: dict, phase: int) -> int:
    """The usable chargers `phase`'s next zone must hold (`min_chargers`, one number per phase; 0 when absent)."""
    wanted = rules.get("min_chargers") or []
    return max(0, int(wanted[phase - 1])) if 0 < phase <= len(wanted) else 0


def usable_chargers(rows: list[str], area: dict, chargers) -> int:
    """How many of `chargers` (cells) a unit standing on floor inside `area` can charge at: the charger's cell or one
    of its four neighbours is a floor cell inside `area` (the engine charges a robot on or four-way beside one)."""
    return sum(1 for x, y in chargers
               if any(inside(area, cell) and _floor(rows, cell)
                      for cell in ((x, y), (x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1))))


def draw_next(rows: list[str], current: dict, rules: dict, seed: int, phase: int, chargers=()) -> dict:
    """The next zone of `phase`, inside `current` (module docstring)."""
    width, height = current["x1"] - current["x0"] + 1, current["y1"] - current["y0"] + 1
    size = _fraction(rules, "size")
    want_w = _side(width, size, rules.get("min_width") or 1)
    want_h = _side(height, size, rules.get("min_height") or 1)
    need = max(1, int(rules.get("min_floor") or 1))
    least = min_chargers(rules, phase)
    rng = random.Random(f"dungeon-zone/{seed}/{phase}")

    def at(x: int, y: int, w: int, h: int) -> dict:
        return rect(x, y, x + w - 1, y + h - 1)

    def count(cand: dict) -> int:
        return usable_chargers(rows, cand, chargers)

    for _ in range(DRAWS):
        cand = at(rng.randint(current["x0"], current["x1"] - want_w + 1),
                  rng.randint(current["y0"], current["y1"] - want_h + 1), want_w, want_h)
        if _good(rows, cand, need) and (not least or count(cand) >= least):
            return cand
    w, h = want_w, want_h
    while True:
        good = [at(x, y, w, h) for y in range(current["y0"], current["y1"] - h + 2)
                for x in range(current["x0"], current["x1"] - w + 2) if _good(rows, at(x, y, w, h), need)]
        if good and least:
            # the positions with enough usable chargers; when there are none, those with the most
            counts = [min(least, count(g)) for g in good]
            good = [g for g, n in zip(good, counts) if n == max(counts)]
        if good:
            return good[rng.randrange(len(good))]
        if w == width and h == height:
            return dict(current)                 # nothing fits: the zone stays as it is for this phase
        w, h = min(width, w + 1), min(height, h + 1)


def _floor(rows: list[str], cell) -> bool:
    x, y = cell
    return 0 <= y < len(rows) and 0 <= x < len(rows[y]) and rows[y][x] == "."


def _bfs(rows: list[str], starts, allowed=None) -> dict:
    dist = {s: 0 for s in starts}
    queue = deque(starts)
    while queue:
        x, y = queue.popleft()
        for dx, dy in STEPS:
            there = (x + dx, y + dy)
            if there not in dist and _floor(rows, there) and (allowed is None or allowed(there)):
                dist[there] = dist[(x, y)] + 1
                queue.append(there)
    return dist


def walk_to_next(rows: list[str], current: dict, target: dict) -> int:
    """The most steps a speed-1 unit on any floor cell of `current` needs to reach the nearest floor cell of
    `target`: along floor inside `current` where that is possible (so it stays in the zone), else along any floor."""
    goals = [(x, y) for y in range(target["y0"], target["y1"] + 1) for x in range(target["x0"], target["x1"] + 1)
             if _floor(rows, (x, y))]
    if not goals:
        return 0
    near = _bfs(rows, goals, lambda cell: inside(current, cell))
    anywhere = None
    most = 0
    for y in range(current["y0"], current["y1"] + 1):
        for x in range(current["x0"], current["x1"] + 1):
            if not _floor(rows, (x, y)):
                continue
            steps = near.get((x, y))
            if steps is None:
                anywhere = anywhere if anywhere is not None else _bfs(rows, goals)
                steps = anywhere.get((x, y), 0)
            most = max(most, steps)
    return most


def edge_moves(start: dict, end: dict) -> int:
    """How many one-cell moves the edge with the longest way takes from `start` to `end`."""
    return max(abs(start[key] - end[key]) for key in RECT_KEYS)


def shrunk(start: dict, end: dict, moves: int) -> dict:
    """`start` with every edge moved up to `moves` cells toward `end`."""
    out = {}
    for key in RECT_KEYS:
        gap = end[key] - start[key]
        out[key] = start[key] + max(-moves, min(moves, gap))
    return out


def advance(zone: dict, rows: list[str], rules: dict, turn: int, chargers=()) -> list[tuple[int, dict]]:
    """Move the zone state on to `turn` (called once per turn, in order): phases are announced, shrink and end.
    `chargers` are the map's charger cells (for `min_chargers`). Returns the phases announced this turn, each as
    (its number, its next zone)."""
    period = max(1, int(rules.get("edge_period") or 1))
    announced = []
    while True:
        if zone["next"] is None:
            if zone["announce"] is None or turn < zone["announce"]:
                return announced
            number = zone["phase"] + 1
            zone["phase"], zone["from"], zone["announce"] = number, dict(zone["rect"]), None
            zone["next"] = draw_next(rows, zone["rect"], rules, zone["seed"], number, chargers)
            announced.append((number, dict(zone["next"])))
            zone["walk"] = walk_to_next(rows, zone["from"], zone["next"])
            wait = math.ceil(zone["walk"] * float(rules.get("wait_margin") or 1.0)) + int(rules.get("wait_buffer") or 0)
            zone["shrink_start"] = turn + wait
            zone["shrink_end"] = zone["shrink_start"] + edge_moves(zone["from"], zone["next"]) * period
        if turn < zone["shrink_end"]:
            zone["rect"] = shrunk(zone["from"], zone["next"], max(0, turn - zone["shrink_start"]) // period)
            return announced
        zone["rect"], zone["next"], zone["from"] = dict(zone["next"]), None, None
        if zone["phase"] < int(rules.get("phases") or 0):
            zone["announce"] = turn + int(rules.get("pause") or 0)
        else:
            zone["final_at"] = turn                           # the last phase has shrunk: the zone is final
        if zone["announce"] is None or zone["announce"] > turn:
            return announced


def sudden_death_start(zone: dict, rules: dict) -> int | None:
    """The turn sudden death starts, or None (switched off, or the zone not final yet)."""
    after = rules.get("sudden_death_after")
    if after is None or not rules.get("sudden_death_every") or zone.get("final_at") is None:
        return None
    return zone["final_at"] + int(after)


def sudden_death(zone: dict, rules: dict, turn: int) -> int | None:
    """The damage every unit takes this turn in sudden death, or None before it (module docstring)."""
    start = sudden_death_start(zone, rules)
    if start is None or turn < start:
        return None
    doublings = 1 + (turn - start) // int(rules["sudden_death_every"])
    return damage(rules, zone["phase"]) * 2 ** doublings


def view(zone: dict, rules: dict, turn: int) -> dict:
    """What the bots and the replay read: `current`, `next` (None when no phase is in progress), `phase`, `state`
    (`waiting` before a phase is announced or before its shrink, `shrinking`, `final` after the last phase),
    `announce_in` (turns until the next phase is announced; None while one is in progress or none is left),
    `shrink_starts_in` and `shrink_ends_in` (turns, for the phase in progress; None otherwise), `walk` (the phase's
    longest walk to the next zone, which set its wait), `damage` (per turn outside now; in sudden death, everywhere),
    `sudden_death_in` (turns until sudden death; None before the zone is final or when it is switched off) and
    `sudden_death` (whether it is on now)."""
    phase, nxt = zone["phase"], zone["next"]
    start = sudden_death_start(zone, rules)
    if nxt is not None:
        state = "waiting" if turn < zone["shrink_start"] else "shrinking"
    else:
        state = "final" if zone["announce"] is None else "waiting"
    return {"current": dict(zone["rect"]), "next": dict(nxt) if nxt is not None else None, "phase": phase,
            "state": state,
            "announce_in": None if zone["announce"] is None else max(0, zone["announce"] - turn),
            "shrink_starts_in": max(0, zone["shrink_start"] - turn) if nxt is not None else None,
            "shrink_ends_in": max(0, zone["shrink_end"] - turn) if nxt is not None else None,
            "walk": zone["walk"] if nxt is not None else None,
            "damage": sudden_death(zone, rules, turn) or damage(rules, phase),
            "sudden_death_in": None if start is None else max(0, start - turn),
            "sudden_death": start is not None and turn >= start}
