from collections import deque
from fractions import Fraction

DIRS = (("N", 0, -1), ("E", 1, 0), ("S", 0, 1), ("W", -1, 0))


def d2(a, b):
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2


def inside(rect, p):
    return rect["x0"] <= p[0] <= rect["x1"] and rect["y0"] <= p[1] <= rect["y1"]


def line_cells(a, b):
    x, y = a
    tx, ty = b
    dx, dy = tx - x, ty - y
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    nx = Fraction(1, 2 * abs(dx)) if dx else None
    ny = Fraction(1, 2 * abs(dy)) if dy else None
    ix = Fraction(1, abs(dx)) if dx else None
    iy = Fraction(1, abs(dy)) if dy else None
    out = []
    while (x, y) != (tx, ty):
        if ny is None or (nx is not None and nx < ny):
            x += sx
            nx += ix
        elif nx is None or ny < nx:
            y += sy
            ny += iy
        else:
            x, y = x + sx, y + sy
            nx += ix
            ny += iy
        out.append((x, y))
    return out


def tile(team, p):
    x, y = p
    if x < 0 or y < 0 or x >= team["w"] or y >= team["h"]:
        return "#"
    return chr(team["map"][y * team["w"] + x])


def sees(team, a, b, radius):
    if d2(a, b) > radius * radius:
        return False
    x, y = a
    tx, ty = b
    dx, dy = tx - x, ty - y
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    nx = Fraction(1, 2 * abs(dx)) if dx else None
    ny = Fraction(1, 2 * abs(dy)) if dy else None
    ix = Fraction(1, abs(dx)) if dx else None
    iy = Fraction(1, abs(dy)) if dy else None
    while (x, y) != (tx, ty):
        if ny is None or (nx is not None and nx < ny):
            x += sx
            nx += ix
        elif nx is None or ny < nx:
            y += sy
            ny += iy
        else:
            if tile(team, (x + sx, y)) == "#" or tile(team, (x, y + sy)) == "#":
                return False
            x, y = x + sx, y + sy
            nx += ix
            ny += iy
        if (x, y) != (tx, ty) and tile(team, (x, y)) == "#":
            return False
    return True


def prepare(obs, team):
    turn = obs["turn"]
    if team.get("w") != obs["width"] or team.get("h") != obs["height"]:
        team.clear()
        team.update(w=obs["width"], h=obs["height"], map=bytearray(b" " * (obs["width"] * obs["height"])), seen={})
    if team.get("turn") != turn:
        team["turn"] = turn
        team["claims"] = {}
        team["vacating"] = set()
        team["charging"] = set()
    if team.get("map_turn") != turn:
        w = team["w"]
        cells = team["map"]
        for y, row in enumerate(obs["view"]):
            base = y * w
            for x, ch in enumerate(row):
                if ch != " ":
                    cells[base + x] = ord(ch)
        team["map_turn"] = turn
        current = {e["id"] for e in obs["enemies"]}
        seen = team.setdefault("seen", {})
        for e in obs["enemies"]:
            seen[e["id"]] = [e["x"], e["y"], turn, e["hp"], e["kind"], e["owner"], e.get("stopped", False)]
        for uid, value in list(seen.items()):
            x, y, stamp = value[:3]
            if uid not in current and obs["view"][y][x] != " " and turn - stamp > 1:
                del seen[uid]
        enemies = obs["enemies"]
        if enemies:
            own = [(u["x"], u["y"]) for u in obs["units"]]
            def key(e):
                p = (e["x"], e["y"])
                near = min(d2(p, q) for q in own)
                return (e["hp"] + 0.35 * near ** 0.5 - (22 if e["kind"] == "avatar" else 0)
                        - (4 if e["kind"] == "scout" else 0) - (5 if e.get("stopped") else 0), e["id"])
            team["focus"] = min(enemies, key=key)["id"]
        elif team.get("focus") not in team.get("seen", {}):
            team["focus"] = None


def target_key(e, here, focus):
    p = (e["x"], e["y"])
    return (e["hp"] + 0.3 * d2(here, p) ** 0.5 - (24 if e["kind"] == "avatar" else 0)
            - (7 if e["id"] == focus else 0) - (4 if e["kind"] == "scout" else 0)
            - (5 if e.get("stopped") else 0), d2(here, p), e["id"])


def reachable(me, obs, team, radius):
    here = (me["x"], me["y"])
    return [e for e in obs["enemies"] if sees(team, here, (e["x"], e["y"]), radius)]


def find_path(start, goal, obs, team, extra=(), rect=None):
    w, h = team["w"], team["h"]
    blocked = {p[1] * w + p[0] for p in extra}
    own = {(u["x"], u["y"]) for u in obs["units"] if u["id"] != obs["me"]}
    blocked |= {p[1] * w + p[0] for p in own}
    blocked |= {p[1] * w + p[0] for p in team.get("claims", {})}
    start_i = start[1] * w + start[0]
    goal_i = goal[1] * w + goal[0] if goal is not None else None
    if rect is not None and inside(rect, start):
        return [], []
    if start_i == goal_i:
        return [], []
    prev = {start_i: None}
    queue = deque([start_i])
    found = None
    while queue:
        cur = queue.popleft()
        x, y = cur % w, cur // w
        for name, dx, dy in DIRS:
            nx, ny = x + dx, y + dy
            if nx < 0 or ny < 0 or nx >= w or ny >= h:
                continue
            ni = ny * w + nx
            if ni in prev:
                continue
            is_goal = ni == goal_i or (rect is not None and inside(rect, (nx, ny)))
            if ni in blocked:
                continue
            if team["map"][ni] == 35:
                continue
            prev[ni] = (cur, name)
            if is_goal:
                found = ni
                queue.clear()
                break
            queue.append(ni)
    if found is None:
        return None
    dirs, cells = [], []
    cur = found
    while cur != start_i:
        old, name = prev[cur]
        dirs.append(name)
        cells.append((cur % w, cur // w))
        cur = old
    dirs.reverse()
    cells.reverse()
    return dirs, cells


def claim_move(me, dirs, cells, team):
    if not dirs:
        return {}
    here = (me["x"], me["y"])
    team["vacating"].add(here)
    n = min(len(dirs), me.get("steps", 1))
    for p in cells[:n]:
        team["claims"][p] = me["id"]
    return {"move": dirs[:n]}


def approach(me, enemy, obs, team, attack_range=0, standoff=0):
    here = (me["x"], me["y"])
    target = (enemy["x"], enemy["y"])
    found = find_path(here, target, obs, team)
    if not found:
        return {}
    dirs, cells = found
    keep = len(dirs)
    occupied = {(e["x"], e["y"]) for e in obs["enemies"]}
    for i, p in enumerate(cells):
        if attack_range and sees(team, p, target, attack_range):
            keep = i + 1
            break
        if standoff and d2(p, target) <= standoff * standoff and sees(team, p, target, standoff + 2):
            keep = i + 1
            break
        if p in occupied:
            keep = i
            break
    return claim_move(me, dirs[:keep], cells[:keep], team)


def zone_rect(obs):
    return obs["zone"]["next"] or obs["zone"]["current"]


def to_zone(me, obs, team):
    rect = zone_rect(obs)
    here = (me["x"], me["y"])
    if inside(rect, here):
        x, y = (rect["x0"] + rect["x1"]) // 2, (rect["y0"] + rect["y1"]) // 2
        inner = {"x0": max(rect["x0"], x - 2), "x1": min(rect["x1"], x + 2),
                 "y0": max(rect["y0"], y - 2), "y1": min(rect["y1"], y + 2)}
        if inside(inner, here):
            return {}
        rect = inner
    found = find_path(here, None, obs, team, rect=rect)
    if not found:
        return {}
    return claim_move(me, *found, team)


def to_center(me, obs, team):
    rect = obs["zone"]["current"]
    x, y = (rect["x0"] + rect["x1"]) // 2, (rect["y0"] + rect["y1"]) // 2
    target = {"x0": max(rect["x0"], x - 2), "x1": min(rect["x1"], x + 2),
              "y0": max(rect["y0"], y - 2), "y1": min(rect["y1"], y + 2)}
    found = find_path((me["x"], me["y"]), None, obs, team, rect=target)
    return claim_move(me, *found, team) if found else {}


def known_chargers(team):
    w = team["w"]
    return [(i % w, i // w) for i, value in enumerate(team["map"]) if value == 67]


def nearest_charger(me, obs, team):
    z = zone_rect(obs)
    chargers = [c for c in known_chargers(team) if inside(z, c)
                or any(0 <= c[0] + dx < team["w"] and 0 <= c[1] + dy < team["h"]
                       and inside(z, (c[0] + dx, c[1] + dy)) and tile(team, (c[0] + dx, c[1] + dy)) != "#"
                       for _, dx, dy in DIRS)]
    if not chargers:
        return None
    here = (me["x"], me["y"])
    return min(chargers, key=lambda p: (d2(here, p), p))


def candidates(me, obs, team):
    here = (me["x"], me["y"])
    blocked = {(u["x"], u["y"]) for u in obs["units"] if u["id"] != me["id"]}
    blocked |= {(e["x"], e["y"]) for e in obs["enemies"]}
    blocked |= set(team.get("claims", {}))
    out = [(here, [], [])]
    frontier = [(here, [], [])]
    for _ in range(me.get("steps", 1)):
        nxt = []
        for p, dirs, cells in frontier:
            for name, dx, dy in DIRS:
                q = (p[0] + dx, p[1] + dy)
                if q in blocked or tile(team, q) == "#":
                    continue
                if any(q == old for old, _, _ in out):
                    continue
                nd, nc = dirs + [name], cells + [q]
                out.append((q, nd, nc))
                nxt.append((q, nd, nc))
        frontier = nxt
    return out


def danger_at(p, obs, team, avatar=False):
    risk = 0.0
    for e in obs["enemies"]:
        q = (e["x"], e["y"])
        dist = d2(p, q) ** 0.5
        if e.get("stunned"):
            continue
        if e["kind"] == "melee":
            risk += max(0.0, 7.0 - dist) * 4.0
            if dist <= 1.5:
                risk += 40
        elif e["kind"] == "ranged":
            risk += max(0.0, 6.5 - dist) * (2.0 if avatar else 0.8)
            if dist <= 5 and sees(team, q, p, 5):
                risk += 5 if avatar else 1
        elif e["kind"] == "avatar":
            risk += max(0.0, 3.0 - dist) * 2
        else:
            risk += max(0.0, 4.0 - dist)
    rect = zone_rect(obs)
    if not inside(rect, p):
        risk += 1000
    if not inside(obs["zone"]["current"], p):
        risk += 100
    return risk


def flee(me, obs, team, toward_friends=False):
    here = (me["x"], me["y"])
    friends = [(u["x"], u["y"]) for u in obs["units"] if u["kind"] != "avatar" and u["id"] != me["id"]]
    best = None
    for p, dirs, cells in candidates(me, obs, team):
        risk = danger_at(p, obs, team, me["kind"] == "avatar")
        if toward_friends and friends:
            risk += 0.35 * min(d2(p, q) ** 0.5 for q in friends)
        risk += 0.03 * len(dirs)
        item = (risk, -d2(p, here), len(dirs), p, dirs, cells)
        if best is None or item[:4] < best[:4]:
            best = item
    if best is None:
        return {}
    return claim_move(me, best[4], best[5], team)


def melee_dash(me, obs, team, focus):
    stats = obs["rules"]["kinds"]["melee"]
    cfg = stats["blink"]
    if me.get("blink_ready_in", 1) or me["energy"] < cfg["energy"] + 4:
        return None
    here = (me["x"], me["y"])
    occupied = {(u["x"], u["y"]): u["id"] for u in obs["units"]}
    occupied.update({(e["x"], e["y"]): e["id"] for e in obs["enemies"]})
    enemies = {e["id"]: e for e in obs["enemies"]}
    choices = []
    for e in obs["enemies"]:
        target = (e["x"], e["y"])
        if not sees(team, here, target, cfg["range"]):
            continue
        if d2(here, target) <= 4:
            continue
        path = line_cells(here, target)
        if any(tile(team, p) == "#" for p in path):
            continue
        landing = next((p for p in reversed(path) if p not in occupied), None)
        if landing is None:
            continue
        struck = next((occupied[p] for p in path if p in occupied and occupied[p] in enemies), None)
        if struck is None:
            continue
        victim = enemies[struck]
        score = victim["hp"] - (35 if victim["kind"] == "avatar" else 0) - (8 if victim["id"] == focus else 0)
        choices.append((score, d2(here, target), e["id"], target))
    if choices:
        return {"blink": list(min(choices)[3])}
    return None


def charging(me, obs, team, memory):
    if me["energy"] is None or me["energy"] == 0:
        return None
    maximum = me["max_energy"]
    here = (me["x"], me["y"])
    near_enemy = any(d2(here, (e["x"], e["y"])) <= 36 for e in obs["enemies"])
    if memory.get("charge") and (me["energy"] >= maximum - 8 or (near_enemy and me["energy"] > 20)):
        memory["charge"] = False
    threshold = 80 if me["kind"] == "scout" else 115
    if (me["energy"] <= threshold and not near_enemy) or me["energy"] <= 15:
        memory["charge"] = True
    adjacent = [c for c in known_chargers(team) if abs(c[0] - here[0]) + abs(c[1] - here[1]) <= 1]
    if adjacent and not near_enemy and me["energy"] < maximum - 20:
        memory["charge"] = True
    if not memory.get("charge"):
        return None
    charger = nearest_charger(me, obs, team)
    if charger is None:
        memory["seek_charge"] = True
        return None
    memory["seek_charge"] = False
    adjacent = [c for c in adjacent if c not in team["charging"]]
    if adjacent and me["energy"] < maximum:
        team["charging"].add(adjacent[0])
        return {"charge": True}
    found = find_path(here, charger, obs, team)
    if found:
        return claim_move(me, *found, team)
    return {}


def repair_hold(me, obs):
    avatar = obs["units"][0]
    repair = avatar.get("repair")
    if repair and repair.get("robot") == me["id"]:
        return True
    return False


def choose_seen(me, obs, team):
    here = (me["x"], me["y"])
    turn = obs["turn"]
    focus = team.get("focus")
    if focus in team.get("seen", {}):
        value = team["seen"][focus]
        if obs["in"][value[5]] and turn - value[2] <= 80:
            return (value[0], value[1])
    fighters = [u for u in obs["units"] if u["kind"] in ("melee", "ranged")]
    anchor = (fighters[0]["x"], fighters[0]["y"]) if fighters else here
    choices = []
    for uid, value in team.get("seen", {}).items():
        x, y, stamp, hp, kind, owner, stopped = value
        if owner >= len(obs["in"]) or not obs["in"][owner] or turn - stamp > 60:
            continue
        score = hp + 0.22 * d2(anchor, (x, y)) ** 0.5 + 0.2 * (turn - stamp) - (18 if kind == "avatar" else 0)
        choices.append((score, uid, (x, y)))
    return min(choices)[2] if choices else None


def robot_step(obs, memory, team, me):
    kind = me["kind"]
    stats = obs["rules"]["kinds"][kind]
    here = (me["x"], me["y"])
    if me.get("stunned"):
        return {}
    z = zone_rect(obs)
    urgent_zone = not inside(obs["zone"]["current"], here) or (obs["zone"]["next"] is not None
                    and not inside(z, here) and (obs["zone"].get("shrink_starts_in") or 0) <= 12)
    if urgent_zone:
        order = to_zone(me, obs, team)
        if order:
            return order
    charge = charging(me, obs, team, memory)
    if charge is not None and (me["energy"] <= 25 or not obs["enemies"]):
        return charge
    attack_range = stats["range"]
    targets = reachable(me, obs, team, attack_range) if stats["attack"] else []
    focus = team.get("focus")
    best = min(targets, key=lambda e: target_key(e, here, focus)) if targets else None
    if repair_hold(me, obs):
        if best:
            return {"attack": best["id"]}
        return charge or {}
    guard_focus = None
    if (obs["players"] == 4 or obs["players"] >= 6) and kind == "melee" and me.get("slot") == 0:
        avatar = obs["units"][0]
        ap = (avatar["x"], avatar["y"])
        threats = [e for e in obs["enemies"] if d2(ap, (e["x"], e["y"])) <= 100]
        if threats:
            guard_focus = min(threats, key=lambda e: (d2(ap, (e["x"], e["y"])), e["id"]))["id"]
        elif not best:
            if d2(here, ap) > 16:
                order = approach(me, avatar, obs, team, standoff=2)
                if order:
                    return order
            return charge or {}
    if kind == "scout":
        pulse = stats["pulse"]
        hits = reachable(me, obs, team, pulse["radius"])
        useful = [e for e in hits if not e.get("stunned") or e["hp"] <= 1]
        if (me.get("pulse_ready_in", 1) == 0 and me["energy"] >= pulse["energy"] and useful
                and (len(hits) > 1 or any(e["kind"] == "avatar" for e in hits) or useful)):
            return {"pulse": True}
        close = [e for e in obs["enemies"] if d2(here, (e["x"], e["y"])) <= 16]
        if close:
            return flee(me, obs, team, True)
        visible = [e for e in obs["enemies"] if e["kind"] != "scout"]
        if visible:
            enemy = min(visible, key=lambda e: target_key(e, here, focus))
            return approach(me, enemy, obs, team, standoff=3)
    else:
        if kind == "ranged" and best:
            urgent = best["hp"] <= stats["attack"] or (best["kind"] == "avatar" and best["hp"] <= 2 * stats["attack"])
            threatened = any(e["kind"] in ("melee", "avatar") and not e.get("stunned")
                             and d2(here, (e["x"], e["y"])) <= 4 for e in obs["enemies"])
            if threatened and not urgent:
                escape = flee(me, obs, team, True)
                if escape and danger_at((me["x"], me["y"]), obs, team) > 8:
                    return escape
            return {"attack": best["id"]}
        if best:
            if kind == "melee":
                return {"attack": best["id"]}
        if kind == "melee" and obs["enemies"]:
            dash = melee_dash(me, obs, team, guard_focus or focus)
            if dash:
                return dash
        if obs["enemies"]:
            enemy = next((e for e in obs["enemies"] if e["id"] == guard_focus), None)
            if enemy is None:
                enemy = min(obs["enemies"], key=lambda e: target_key(e, here, focus))
            order = approach(me, enemy, obs, team, attack_range=attack_range)
            if order and kind == "melee":
                steps = len(order.get("move", []))
                end = (enemy["x"], enemy["y"])
                if steps:
                    # Recompute the endpoint from the actual planned path.
                    end = here
                    for name in order["move"]:
                        dx, dy = next((dx, dy) for n, dx, dy in DIRS if n == name)
                        end = (end[0] + dx, end[1] + dy)
                after = [e for e in obs["enemies"] if sees(team, end, (e["x"], e["y"]), attack_range)]
                if after:
                    order["attack"] = min(after, key=lambda e: target_key(e, end, focus))["id"]
                elif not order.get("move"):
                    return {"attack": best["id"]} if best else {}
            if order:
                return order
    if charge is not None:
        return charge
    avatar = obs["units"][0]
    ap = (avatar["x"], avatar["y"])
    if (me["hp"] < 0.38 * me["max_hp"] and d2(here, ap) <= 196
            and not any(d2(here, (e["x"], e["y"])) <= 36 for e in obs["enemies"])):
        if abs(here[0] - ap[0]) + abs(here[1] - ap[1]) <= 1:
            return {}
        goals = [(ap[0] + dx, ap[1] + dy) for _, dx, dy in DIRS]
        paths = [find_path(here, g, obs, team) for g in goals if tile(team, g) != "#"]
        paths = [p for p in paths if p]
        if paths:
            dirs, cells = min(paths, key=lambda p: len(p[0]))
            return claim_move(me, dirs, cells, team)
    z = zone_rect(obs)
    urgent_zone = not inside(obs["zone"]["current"], here) or (obs["zone"]["next"] is not None
                    and not inside(z, here) and (obs["zone"].get("shrink_starts_in") or 0) <= 12)
    if urgent_zone:
        order = to_zone(me, obs, team)
        if order:
            return order
    if memory.get("seek_charge") and not obs["enemies"]:
        return explore(me, obs, team)
    if not obs["enemies"]:
        fighters = sorted((u for u in obs["units"] if u["kind"] in ("melee", "ranged")), key=lambda u: u["slot"])
        if fighters:
            leader = fighters[0]
            lp = (leader["x"], leader["y"])
            if me["id"] == leader["id"] and any(d2(lp, (u["x"], u["y"])) > 100 for u in fighters[1:]):
                return {}
            if me["id"] != leader["id"]:
                limit = 100 if kind == "scout" else 9
                if d2(here, lp) > limit:
                    order = approach(me, leader, obs, team, standoff=5 if kind == "scout" else 2)
                    if order:
                        return order
    goal = choose_seen(me, obs, team)
    if goal is not None and goal != here:
        found = find_path(here, goal, obs, team)
        if found:
            return claim_move(me, *found, team)
    if not inside(z, here) or obs["zone"]["phase"] > 0:
        order = to_zone(me, obs, team)
        if order:
            return order
    if kind == "scout" and obs["zone"]["phase"] == 0 and obs["turn"] < 50:
        return explore(me, obs, team)
    if obs["zone"]["phase"] == 0:
        order = to_center(me, obs, team)
        if order:
            return order
    return explore(me, obs, team) if kind == "scout" else {}


def explore(me, obs, team):
    here = (me["x"], me["y"])
    w, h = team["w"], team["h"]
    z = zone_rect(obs)
    unknown = []
    for y in range(max(0, here[1] - 18), min(h, here[1] + 19)):
        for x in range(max(0, here[0] - 18), min(w, here[0] + 19)):
            if team["map"][y * w + x] == 32 and (obs["zone"]["phase"] == 0 or inside(z, (x, y))):
                unknown.append((x, y))
    slot = me.get("slot") or 0
    if not unknown and obs["zone"]["phase"] > 0:
        for y in range(z["y0"], z["y1"] + 1):
            for x in range(z["x0"], z["x1"] + 1):
                p = (x, y)
                if 0 <= x < w and 0 <= y < h and tile(team, p) != "#" and (x + 3 * y + slot + obs["turn"] // 12) % 11 == 0:
                    unknown.append(p)
    if not unknown:
        return to_zone(me, obs, team)
    unknown.sort(key=lambda p: (d2(here, p) + ((p[0] * 17 + p[1] * 31 + slot * 13 + obs["turn"] // 15) % 23), p))
    for goal in unknown[:8]:
        found = find_path(here, goal, obs, team)
        if found:
            return claim_move(me, *found, team)
    return {}


def avatar_step(obs, memory, team, me):
    here = (me["x"], me["y"])
    stats = obs["rules"]["avatar"]
    if me.get("stunned"):
        return {}
    targets = reachable(me, obs, team, stats["range"])
    close = [e for e in obs["enemies"] if d2(here, (e["x"], e["y"])) <= 64
             or (e["kind"] == "ranged" and sees(team, here, (e["x"], e["y"]), 6))]
    if close:
        escape = flee(me, obs, team, True)
        current_risk = danger_at(here, obs, team, True)
        if escape:
            end = here
            for name in escape["move"]:
                dx, dy = next((dx, dy) for n, dx, dy in DIRS if n == name)
                end = (end[0] + dx, end[1] + dy)
            if danger_at(end, obs, team, True) < current_risk - 0.1:
                return escape
        if targets:
            return {"attack": min(targets, key=lambda e: target_key(e, here, team.get("focus")))["id"]}
        return escape
    z = zone_rect(obs)
    urgent_zone = not inside(obs["zone"]["current"], here) or (obs["zone"]["next"] is not None
                    and not inside(z, here) and (obs["zone"].get("shrink_starts_in") or 0) <= 20)
    if urgent_zone:
        order = to_zone(me, obs, team)
        if order:
            return order
    robots = [u for u in obs["units"] if u["kind"] != "avatar"]
    adjacent = [u for u in robots if abs(u["x"] - here[0]) + abs(u["y"] - here[1]) == 1
                and (u["energy"] == 0 or u["hp"] < u["max_hp"])]
    if adjacent:
        patient = min(adjacent, key=lambda u: (u["energy"] != 0, u["hp"] / u["max_hp"], u["id"]))
        return {"repair": patient["id"]}
    needy = [u for u in robots if (u["energy"] == 0 and inside(zone_rect(obs), (u["x"], u["y"])))
             or (u["hp"] < 0.65 * u["max_hp"] and d2(here, (u["x"], u["y"])) <= 400)]
    if needy:
        patient = min(needy, key=lambda u: (u["energy"] != 0, d2(here, (u["x"], u["y"])), u["id"]))
        p = (patient["x"], patient["y"])
        goals = [(p[0] + dx, p[1] + dy) for _, dx, dy in DIRS]
        paths = [find_path(here, g, obs, team) for g in goals if tile(team, g) != "#"]
        paths = [p for p in paths if p]
        if paths:
            dirs, cells = min(paths, key=lambda p: len(p[0]))
            return claim_move(me, dirs, cells, team)
    if not inside(zone_rect(obs), here):
        return to_zone(me, obs, team)
    if obs["zone"]["state"] == "final" and obs["enemies"]:
        return flee(me, obs, team, True)
    return {}


def step(obs, memory, team):
    memory = memory or {}
    prepare(obs, team)
    me = next(u for u in obs["units"] if u["id"] == obs["me"])
    if me["kind"] == "avatar":
        order = avatar_step(obs, memory, team, me)
    else:
        order = robot_step(obs, memory, team, me)
    return order or {}, memory
