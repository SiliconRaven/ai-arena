"""Rooms-and-corridors maps with fair-ish spawn points (standard library only).

A lean rewrite after ai-rpg `simulations/dungeon/layout.py` (commit 84fb0549): rectangular rooms that do not touch,
joined by straight L-shaped corridors (a spanning tree by room-centre distance plus a few extra corridors), the outer
ring always wall. No shops, chests or monsters. Spawns are room centres chosen to keep the players far apart by walking
distance. Chargers (v0.2, after ai-rpg `layout.py`'s fairness rule) stand on room floor, at least
`charger_min_distance` steps from every spawn, and fairly: the largest over the smallest walking distance from a spawn
to its nearest charger is at most `charger_fairness`; a layout where `placement_tries` draws find no fair set is
dropped. Everything random comes from `random.Random(f"dungeon-lab-map/{seed}")`.

More than `area_players` players (v0.6, up to 10): the map's area, room counts, extra corridors, room tries and
chargers grow in proportion to the players (`params_for`; the spawn distances stay), and when the random draws find
no fair charger set, one is built: a distance D is drawn, every spawn gets a charger between D and
`charger_fairness` x D steps from it and at least D from every other spawn, and the rest are drawn from cells at
least D from every spawn, so each spawn's nearest charger is between D and `charger_fairness` x D. Maps for up to
`area_players` players are exactly as before.
"""
from __future__ import annotations

from collections import deque
import math
import random

STEPS = ((0, -1), (1, 0), (0, 1), (-1, 0))


class MapError(RuntimeError):
    """No map met the parameters within the tries allowed."""


def walk_distances(rows: list[str], start) -> dict[tuple[int, int], int]:
    """Four-way walking distance from `start` to every floor cell reachable from it."""
    start = tuple(start)
    seen = {start: 0}
    queue = deque([start])
    while queue:
        x, y = queue.popleft()
        for dx, dy in STEPS:
            there = (x + dx, y + dy)
            if there not in seen and rows[there[1]][there[0]] == ".":
                seen[there] = seen[(x, y)] + 1
                queue.append(there)
    return seen


def _rooms(rng: random.Random, width: int, height: int, p: dict) -> list[dict]:
    rooms: list[dict] = []
    wanted = rng.randint(p["min_rooms"], p["max_rooms"])
    for _ in range(p["room_tries"]):
        if len(rooms) >= wanted:
            break
        w, h = rng.randint(p["room_min"], p["room_max"]), rng.randint(p["room_min"], p["room_max"])
        if w > width - 2 or h > height - 2:
            continue
        x, y = rng.randint(1, width - 1 - w), rng.randint(1, height - 1 - h)
        room = {"x": x, "y": y, "w": w, "h": h}
        # Keep one wall cell between rooms so each stays a room.
        if all(x + w + 1 <= r["x"] or r["x"] + r["w"] + 1 <= x or y + h + 1 <= r["y"] or r["y"] + r["h"] + 1 <= y
               for r in rooms):
            rooms.append(room)
    return rooms


def _centre(room: dict) -> tuple[int, int]:
    return room["x"] + room["w"] // 2, room["y"] + room["h"] // 2


def _carve(grid: list[list[str]], x: int, y: int, size: int) -> None:
    for yy in range(y, y + size):
        for xx in range(x, x + size):
            if 0 < xx < len(grid[0]) - 1 and 0 < yy < len(grid) - 1:
                grid[yy][xx] = "."


def _corridor(grid: list[list[str]], rng: random.Random, a, b, size: int) -> None:
    (ax, ay), (bx, by) = a, b
    corner = (bx, ay) if rng.random() < 0.5 else (ax, by)
    for (sx, sy), (ex, ey) in ((a, corner), (corner, b)):
        for x in range(min(sx, ex), max(sx, ex) + 1):
            for y in range(min(sy, ey), max(sy, ey) + 1):
                _carve(grid, x, y, size)


def _spawns(rng: random.Random, rows: list[str], rooms: list[dict], players: int) -> tuple[list, int]:
    """Room centres for `players` spawns, farthest-first from a random room; and the smallest walk between two."""
    centres = [_centre(room) for room in rooms]
    distances = {c: walk_distances(rows, c) for c in centres}
    chosen = [centres[rng.randrange(len(centres))]]
    while len(chosen) < players:
        rest = [c for c in centres if c not in chosen]
        best = max(rest, key=lambda c: (min(distances[k].get(c, -1) for k in chosen), -centres.index(c)))
        chosen.append(best)
    rng.shuffle(chosen)
    least = min(distances[a].get(b, -1) for i, a in enumerate(chosen) for b in chosen[i + 1:])
    return chosen, least


def params_for(params: dict, players: int) -> dict:
    """The map parameters for `players`: as given up to `area_players` players; beyond, area (both sides by the
    square root), room counts and tries, extra corridors and chargers times players / area_players."""
    base = params.get("area_players")
    if not base or players <= base:
        return params
    f = players / base
    out = dict(params, width=round(params["width"] * math.sqrt(f)), height=round(params["height"] * math.sqrt(f)))
    for key in ("min_rooms", "max_rooms", "room_tries", "extra_corridors", "chargers"):
        out[key] = round(params[key] * f)
    return out


def _chargers(rng: random.Random, rows: list[str], rooms: list[dict], spawns: list, p: dict,
              build: bool = False) -> list | None:
    """`p["chargers"]` fair charger cells on room floor, or None when no draw is fair (`build`: then construct one,
    see the module's docstring)."""
    reach = [walk_distances(rows, s) for s in spawns]
    pool = sorted({(x, y) for room in rooms for y in range(room["y"], room["y"] + room["h"])
                   for x in range(room["x"], room["x"] + room["w"])
                   if all(d.get((x, y), -1) >= p["charger_min_distance"] for d in reach)})
    if len(pool) < p["chargers"]:
        return None
    for _ in range(p["placement_tries"]):
        picked = rng.sample(pool, p["chargers"])
        nearest = [min(d[c] for c in picked) for d in reach]
        if max(nearest) <= p["charger_fairness"] * min(nearest):
            return sorted(picked, key=lambda c: (c[1], c[0]))
    if not build:
        return None
    least = p["charger_min_distance"]
    for _ in range(p["placement_tries"]):
        d = rng.randint(least, 3 * least)
        picked = []
        for i, mine in enumerate(reach):
            own = [c for c in pool if d <= mine[c] <= p["charger_fairness"] * d and c not in picked
                   and all(other[c] >= d for j, other in enumerate(reach) if j != i)]
            if not own:
                break
            picked.append(rng.choice(own))
        else:
            rest = [c for c in pool if c not in picked and all(r[c] >= d for r in reach)]
            if len(rest) >= p["chargers"] - len(picked):
                picked += rng.sample(rest, p["chargers"] - len(picked))
                return sorted(picked, key=lambda c: (c[1], c[0]))
    return None


def generate(seed: int, players: int, params: dict) -> dict:
    """A map for `players` players: `{"rows": [str], "spawns": [[x, y]], "chargers": [[x, y]], "width", "height"}`.
    Raises MapError."""
    build = bool(params.get("area_players")) and players > params["area_players"]
    params = params_for(params, players)
    width, height = params["width"], params["height"]
    rng = random.Random(f"dungeon-lab-map/{seed}")
    for _ in range(params["map_tries"]):
        rooms = _rooms(rng, width, height, params)
        if len(rooms) < max(players, params["min_rooms"]):
            continue
        grid = [["#"] * width for _ in range(height)]
        for room in rooms:
            for y in range(room["y"], room["y"] + room["h"]):
                for x in range(room["x"], room["x"] + room["w"]):
                    grid[y][x] = "."
        joined, waiting = [rooms[0]], rooms[1:]
        while waiting:
            a, b = min(((a, b) for a in joined for b in waiting),
                       key=lambda pair: (abs(_centre(pair[0])[0] - _centre(pair[1])[0])
                                         + abs(_centre(pair[0])[1] - _centre(pair[1])[1])))
            _corridor(grid, rng, _centre(a), _centre(b), params["corridor_width"])
            joined.append(b)
            waiting.remove(b)
        for _ in range(params["extra_corridors"]):
            a, b = rng.sample(rooms, 2)
            _corridor(grid, rng, _centre(a), _centre(b), params["corridor_width"])
        rows = ["".join(row) for row in grid]
        spawns, least = _spawns(rng, rows, rooms, players)
        if least < params["min_spawn_distance"]:
            continue
        chargers = _chargers(rng, rows, rooms, spawns, params, build)
        if chargers is not None:
            return {"rows": rows, "spawns": [list(s) for s in spawns], "chargers": [list(c) for c in chargers],
                    "width": width, "height": height}
    raise MapError(f"no map for seed {seed} with {players} players")
