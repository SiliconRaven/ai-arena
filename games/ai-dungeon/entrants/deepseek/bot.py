"""Hybrid squad program: aggressive independent robots (proven core) plus an avatar that trails its own squad."""

from collections import deque
import math

STEPS = {"N": (0, -1), "E": (1, 0), "S": (0, 1), "W": (-1, 0)}
DIRS = (("N", 0, -1), ("E", 1, 0), ("S", 0, 1), ("W", -1, 0))


def first_step(start, goal, known, blocked, width, height):
    if start == goal:
        return None
    seen, queue = {start: None}, deque([start])
    while queue:
        cell = queue.popleft()
        if cell == goal:
            while seen[cell][0] != start:
                cell = seen[cell][0]
            return seen[cell][1]
        for name, (dx, dy) in STEPS.items():
            nxt = (cell[0] + dx, cell[1] + dy)
            if nxt in seen or known.get(nxt, ".") == "#" or (nxt in blocked and nxt != goal):
                continue
            if not (0 <= nxt[0] < width and 0 <= nxt[1] < height):
                continue
            seen[nxt] = (cell, name)
            queue.append(nxt)
    return None


def path_cells(origin, target):
    from fractions import Fraction
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    next_x = Fraction(1, 2 * abs(dx)) if dx else None
    next_y = Fraction(1, 2 * abs(dy)) if dy else None
    step_x = Fraction(1, abs(dx)) if dx else None
    step_y = Fraction(1, abs(dy)) if dy else None
    cells = []
    while (x, y) != (tx, ty):
        if next_y is None or (next_x is not None and next_x < next_y):
            x += sx
            next_x += step_x
        elif next_x is None or next_y < next_x:
            y += sy
            next_y += step_y
        else:
            x, y = x + sx, y + sy
            next_x += step_x
            next_y += step_y
        cells.append((x, y))
    return cells


def in_range(unit, enemy, reach):
    return (unit["x"] - enemy["x"]) ** 2 + (unit["y"] - enemy["y"]) ** 2 <= reach * reach


def low_on_energy(unit, stats, chargers):
    if not chargers:
        return False
    here = (unit["x"], unit["y"])
    walk = min(abs(c[0] - here[0]) + abs(c[1] - here[1]) for c in chargers)
    return unit["energy"] <= (stats["drain"] + stats["action_drain"]) * (walk + 20)


def inside(r, x, y):
    return r is not None and r["x0"] <= x <= r["x1"] and r["y0"] <= y <= r["y1"]


def centre(r):
    return ((r["x0"] + r["x1"]) // 2, (r["y0"] + r["y1"]) // 2)


def safe_rect(obs):
    z = obs["zone"]
    return z.get("next") or z.get("current")


def update_known(memory, obs):
    known = memory.get("known")
    if known is None:
        known = memory["known"] = {}
    for y, row in enumerate(obs["view"]):
        for x, ch in enumerate(row):
            if ch != " ":
                known[(x, y)] = ch
    return known


def step(obs, memory):
    memory = memory or {}
    unit = next(u for u in obs["units"] if u["id"] == obs["me"])
    if unit["kind"] == "avatar":
        return avatar_step(obs, memory, unit)
    return robot_step(obs, memory, unit)


def avatar_step(obs, memory, me):
    known = update_known(memory, obs)
    here = (me["x"], me["y"])
    w, h = obs["width"], obs["height"]
    enemies = obs["enemies"]
    robots = [u for u in obs["units"] if u["kind"] != "avatar"]
    safe = safe_rect(obs)
    zone = safe or obs["zone"]["current"]
    st = obs["rules"]["avatar"]
    blocked = {(u["x"], u["y"]) for u in obs["units"]} - {here}

    # Finish something adjacent, but never start fights.
    reach = [e for e in enemies if in_range(me, e, st["range"])]
    if reach and min(e["hp"] for e in reach) <= st["attack"]:
        return {"attack": min(reach, key=lambda e: (e["hp"], e["id"]))["id"]}, memory

    threats = [e for e in enemies if e["kind"] != "scout"
               and (e["x"] - here[0]) ** 2 + (e["y"] - here[1]) ** 2 <= 100]
    patients = [r for r in robots if abs(r["x"] - here[0]) + abs(r["y"] - here[1]) == 1
                and (r["energy"] == 0 or r["hp"] < r["max_hp"])]
    if not threats and patients:
        patient = min(patients, key=lambda r: (r["energy"] != 0, r["hp"] / max(1, r["max_hp"]), r["id"]))
        return {"repair": patient["id"]}, memory

    # A stopped robot nearby is worth restarting when the area is quiet.
    stopped = [r for r in robots if r["energy"] == 0]
    if not threats and stopped:
        r = min(stopped, key=lambda u: (u["x"] - here[0]) ** 2 + (u["y"] - here[1]) ** 2)
        if abs(r["x"] - here[0]) + abs(r["y"] - here[1]) == 1:
            return {"repair": r["id"]}, memory
        if (r["x"] - here[0]) ** 2 + (r["y"] - here[1]) ** 2 <= 100:
            direction = first_step(here, (r["x"], r["y"]), known, blocked, w, h)
            if direction:
                return {"move": [direction]}, memory

    if threats:
        # Run from the nearest threat, preferring to stay near the squad and inside the next zone.
        best, bv = None, None
        for y in range(max(0, here[1] - 4), min(h, here[1] + 5)):
            for x in range(max(0, here[0] - 4), min(w, here[0] + 5)):
                c = (x, y)
                if known.get(c, ".") == "#" or c in blocked:
                    continue
                if abs(x - here[0]) + abs(y - here[1]) > 1:
                    continue
                if safe is not None and not inside(safe, x, y):
                    continue
                mind = min((e["x"] - x) ** 2 + (e["y"] - y) ** 2 for e in threats)
                al = min(((r["x"] - x) ** 2 + (r["y"] - y) ** 2 for r in robots), default=25)
                val = mind * 1.5 - al * 1.1
                if best is None or val > bv:
                    best, bv = c, val
        if best is not None and best != here:
            direction = first_step(here, best, known, blocked, w, h)
            if direction:
                return {"move": [direction]}, memory
        return {}, memory

    # March with the squad: stand a little behind its centre, away from the zone centre.
    if robots:
        cx = sum(r["x"] for r in robots) / len(robots)
        cy = sum(r["y"] for r in robots) / len(robots)
        zx, zy = centre(zone)
        dx, dy = zx - cx, zy - cy
        ln = math.hypot(dx, dy)
        if ln > 1:
            ux, uy = dx / ln, dy / ln
        else:
            ux = uy = 0.0
        goal = (round(cx - ux * 3), round(cy - uy * 3))
        if safe is not None and not inside(safe, goal[0], goal[1]):
            goal = (zx, zy)
        # Do not crowd the robots: wait once close enough.
        if (goal[0] - here[0]) ** 2 + (goal[1] - here[1]) ** 2 <= 4:
            return {}, memory
    else:
        chargers = [c for c, ch in known.items() if ch == "C"
                    and (safe is None or inside(safe, c[0], c[1]))]
        if chargers:
            goal = min(chargers, key=lambda c: (abs(c[0] - here[0]) + abs(c[1] - here[1]), c))
        else:
            goal = centre(zone)
    if safe is not None and not inside(safe, here[0], here[1]):
        goal = centre(safe)
    if known.get(goal, ".") == "#" or goal in blocked:
        goal = centre(zone)
    direction = first_step(here, goal, known, blocked, w, h)
    if direction:
        return {"move": [direction]}, memory
    return {}, memory


def robot_step(obs, memory, unit):
    known = update_known(memory, obs)
    last_seen = memory.setdefault("last_seen", {})
    for enemy in obs["enemies"]:
        last_seen[enemy["id"]] = (enemy["x"], enemy["y"], obs["turn"])
    for uid in list(last_seen):
        if obs["turn"] - last_seen[uid][2] > 25:
            del last_seen[uid]
    me = unit
    stats = obs["rules"]["kinds"][me["kind"]]
    here = (me["x"], me["y"])
    safe = safe_rect(obs)
    targets = [e for e in obs["enemies"] if stats["attack"] > 0 and in_range(me, e, stats["range"])]
    if targets:
        return {"attack": min(targets, key=lambda e: (e["hp"], e["kind"] != "avatar", e["id"]))["id"]}, memory
    chargers = [cell for cell, ch in known.items() if ch == "C"]
    full = me["energy"] + obs["rules"]["charger"]["rate"] > stats["max_energy"]
    beside = any(abs(c[0] - here[0]) + abs(c[1] - here[1]) <= 1 for c in chargers)
    memory["charging"] = not full and (memory.get("charging") or low_on_energy(me, stats, chargers))
    if memory["charging"] and beside:
        return {"charge": True}, memory
    avatar = next((u for u in obs["units"] if u["kind"] == "avatar"), None)
    memory["retreat"] = (avatar is not None and me["hp"] < stats["hp"]
                         and (memory.get("retreat") or me["hp"] * 5 <= stats["hp"] * 2))
    if memory["retreat"] and abs(avatar["x"] - here[0]) + abs(avatar["y"] - here[1]) == 1:
        return {}, memory
    zone = safe or obs["zone"]["current"]
    zc = centre(zone)
    goals = sorted(last_seen.items(), key=lambda item: abs(item[1][0] - here[0]) + abs(item[1][1] - here[1]))
    goal = goals[0][1][:2] if goals and me["kind"] != "scout" else zc
    if goals and goal == here:
        last_seen.pop(goals[0][0], None)
        goal = zc
    if memory["charging"]:
        goal = min(chargers, key=lambda c: (abs(c[0] - here[0]) + abs(c[1] - here[1]), c))
    if memory["retreat"]:
        goal = (avatar["x"], avatar["y"])
    pulse = stats.get("pulse")
    if (pulse and me.get("pulse_ready_in", 1) == 0 and me["energy"] >= pulse["energy"] + 40
            and any(not e.get("stunned") and in_range(me, e, pulse["radius"]) for e in obs["enemies"])):
        return {"pulse": True}, memory
    blocked = {(u["x"], u["y"]) for u in obs["units"]} - {here}
    steps = unit.get("steps", stats["speed"])
    blink = stats.get("blink")
    if blink and me.get("blink_ready_in", 1) == 0 and me["energy"] >= blink["energy"] and stats["attack"] > 0:
        for enemy in sorted(obs["enemies"], key=lambda e: (abs(e["x"] - here[0]) + abs(e["y"] - here[1]), e["id"])):
            if abs(enemy["x"] - here[0]) + abs(enemy["y"] - here[1]) <= steps + 1:
                break
            target = (enemy["x"], enemy["y"])
            path = path_cells(here, target)
            enemy_at = {(e["x"], e["y"]) for e in obs["enemies"]}
            if ((target[0] - here[0]) ** 2 + (target[1] - here[1]) ** 2 <= blink["range"] ** 2
                    and all(known.get(c) in (".", "C") for c in path[:-1])
                    and next((c for c in path if c in enemy_at), None) == target
                    and any(c not in blocked for c in path[:-1])):
                return {"blink": list(target)}, memory
    path, at = [], here
    for _ in range(steps):
        direction = first_step(at, goal, known, blocked, obs["width"], obs["height"])
        if direction is None:
            break
        path.append(direction)
        at = (at[0] + STEPS[direction][0], at[1] + STEPS[direction][1])
    if not path:
        return {}, memory
    order = {"move": path}
    if stats.get("move_and_attack") and stats["attack"] > 0:
        moved = {"x": at[0], "y": at[1]}
        reach = [e for e in obs["enemies"] if in_range(moved, e, stats["range"])]
        if reach:
            order["attack"] = min(reach, key=lambda e: (e["hp"], e["id"]))["id"]
    return order, memory
