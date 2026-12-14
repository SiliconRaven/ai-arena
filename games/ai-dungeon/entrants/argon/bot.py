"""Unified centralized Dungeon bot v2 (`step(obs, memory, team)`).

Key improvements in v2:
- Cohesive Squad Formation around a single shared `rally_point` (a known charger inside `target_zone`,
  or the nearest floor cell to the center of `target_zone`): combat robots (`melee`, `ranged`) and
  `avatar` NEVER split up to explore in different directions and NEVER waste `action_drain` wandering
  when already near the rally point.
- Energy conservation & early charging: robots start seeking a charger at `<= 95` energy (or top up
  whenever near a charger and missing >= 25 energy), so they never run out of energy at turn 70.
- Tight leash around `avatar` / `squad_center`: combat units only chase enemies that are visible (or
  seen within 6 turns and within 12 steps of the squad) and inside the safe zone, and immediately
  peel back to protect `avatar` if any enemy approaches within 6 steps of `avatar`.
- Only `scout` roams to discover chargers and enemies (staying within 12 steps of the squad).
"""
from __future__ import annotations

from collections import deque

DIRS = (("N", 0, -1), ("E", 1, 0), ("S", 0, 1), ("W", -1, 0))


def within(a: tuple[int, int], b: tuple[int, int], radius: float) -> bool:
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 <= radius * radius


def line_visible(rows: list[str], origin: tuple[int, int], target: tuple[int, int]) -> bool:
    """Exact integer implementation of game/sight.py supercover ray."""
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    adx, ady = abs(dx), abs(dy)
    nx = ady if adx else None
    ny = adx if ady else None
    step_x = 2 * ady
    step_y = 2 * adx
    while (x, y) != (tx, ty):
        if ny is None or (nx is not None and nx < ny):
            x += sx
            nx += step_x
        elif nx is None or ny < nx:
            y += sy
            ny += step_y
        else:
            if rows[y][x + sx] == "#" or rows[y + sy][x] == "#":
                return False
            x += sx
            y += sy
            nx += step_x
            ny += step_y
        if (x, y) != (tx, ty) and rows[y][x] == "#":
            return False
    return True


def sees(rows: list[str], origin: tuple[int, int], target: tuple[int, int], radius: float) -> bool:
    return within(origin, target, radius) and line_visible(rows, origin, target)


def line_cells(origin: tuple[int, int], target: tuple[int, int]) -> list[tuple[int, int]]:
    """Exact integer implementation of game/sight.py line_cells."""
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    adx, ady = abs(dx), abs(dy)
    nx = ady if adx else None
    ny = adx if ady else None
    step_x = 2 * ady
    step_y = 2 * adx
    cells = []
    while (x, y) != (tx, ty):
        if ny is None or (nx is not None and nx < ny):
            x += sx
            nx += step_x
        elif nx is None or ny < nx:
            y += sy
            ny += step_y
        else:
            x += sx
            y += sy
            nx += step_x
            ny += step_y
        cells.append((x, y))
    return cells


def in_rect(rect: dict, cell: tuple[int, int]) -> bool:
    return rect["x0"] <= cell[0] <= rect["x1"] and rect["y0"] <= cell[1] <= rect["y1"]


def manhattan(a: tuple[int, int], b: tuple[int, int]) -> int:
    return abs(a[0] - b[0]) + abs(a[1] - b[1])


def multi_bfs(
    rows: list[str],
    starts: list[tuple[int, int]],
    w: int,
    h: int,
    needed: set[tuple[int, int]] | None = None,
    max_d: int = 9999,
) -> dict[tuple[int, int], int]:
    dist: dict[tuple[int, int], int] = {}
    q = deque()
    rem = len(needed) if needed else 0
    for s in starts:
        if 0 <= s[0] < w and 0 <= s[1] < h and rows[s[1]][s[0]] != "#" and s not in dist:
            dist[s] = 0
            q.append(s)
            if needed and s in needed:
                rem -= 1
    if needed and rem <= 0:
        return dist
    while q:
        x, y = q.popleft()
        d = dist[(x, y)]
        if d >= max_d:
            continue
        nd = d + 1
        for _, dx, dy in DIRS:
            nx, ny = x + dx, y + dy
            if 0 <= nx < w and 0 <= ny < h and (nx, ny) not in dist and rows[ny][nx] != "#":
                dist[(nx, ny)] = nd
                if needed and (nx, ny) in needed:
                    rem -= 1
                    if rem <= 0:
                        return dist
                q.append((nx, ny))
    return dist


def init_state(w: int, h: int) -> dict:
    return {
        "w": w,
        "h": h,
        "known": [bytearray(b"." * w) for _ in range(h)],
        "seen": [bytearray(w) for _ in range(h)],
        "rows": ["." * w for _ in range(h)],
        "chargers": set(),
        "enemies": {},
        "enemy_blink_ready": {},
        "enemy_pulse_ready": {},
    }


def update_state(obs: dict, state: dict) -> None:
    turn = obs["turn"]
    known = state["known"]
    seen = state["seen"]
    rows = state["rows"]
    chargers = state["chargers"]
    view = obs["view"]

    for y, vrow in enumerate(view):
        if vrow.isspace():
            continue
        krow = known[y]
        srow = seen[y]
        changed = False
        for x, ch in enumerate(vrow):
            if ch != " ":
                if srow[x] == 0:
                    srow[x] = 1
                    changed = True
                if ch == "C":
                    chargers.add((x, y))
                    if krow[x] != 46:
                        krow[x] = 46
                        changed = True
                elif ch == "#":
                    if krow[x] != 35:
                        krow[x] = 35
                        changed = True
                else:
                    if krow[x] != 46:
                        krow[x] = 46
                        changed = True
        if changed:
            rows[y] = krow.decode("ascii")

    for b in obs.get("blinks") or ():
        if b["owner"] != obs["you"]:
            state["enemy_blink_ready"][b["unit"]] = turn + 7
            eid = b["unit"]
            if eid in state["enemies"]:
                state["enemies"][eid]["x"], state["enemies"][eid]["y"] = b["to"]
                state["enemies"][eid]["last_seen"] = turn - 1

    for p in obs.get("pulses") or ():
        if p["owner"] != obs["you"]:
            state["enemy_pulse_ready"][p["unit"]] = turn + 7

    alive_players = obs["in"]
    enemies_db = state["enemies"]
    for eid in list(enemies_db):
        if not alive_players[enemies_db[eid]["owner"]]:
            del enemies_db[eid]

    vis_ids = set()
    for e in obs["enemies"]:
        eid = e["id"]
        vis_ids.add(eid)
        enemies_db[eid] = {
            "id": eid,
            "owner": e["owner"],
            "kind": e["kind"],
            "x": e["x"],
            "y": e["y"],
            "hp": e["hp"],
            "stopped": e.get("stopped", False),
            "stunned": e.get("stunned", 0),
            "last_seen": turn,
            "visible": True,
            "gone_since": None,
        }

    for eid, info in list(enemies_db.items()):
        if eid in vis_ids:
            continue
        info["visible"] = False
        ex, ey = info["x"], info["y"]
        if view[ey][ex] != " ":
            if info["gone_since"] is None:
                info["gone_since"] = turn
            if turn - info["gone_since"] > 6 or turn - info["last_seen"] > 15:
                del enemies_db[eid]
        elif turn - info["last_seen"] > 20:
            del enemies_db[eid]


def plan_turn(obs: dict, state: dict) -> dict[str, dict]:
    update_state(obs, state)
    w, h = state["w"], state["h"]
    rows = state["rows"]
    seen = state["seen"]
    turn = obs["turn"]
    rules = obs["rules"]
    kinds_rules = rules["kinds"]
    avatar_rules = rules["avatar"]
    zone_info = obs["zone"]
    cur_zone = zone_info["current"]
    nxt_zone = zone_info["next"]
    target_zone = nxt_zone or cur_zone

    units = obs["units"]
    unit_by_id = {u["id"]: u for u in units}
    avatar = next((u for u in units if u["kind"] == "avatar"), units[0])
    apos = (avatar["x"], avatar["y"])
    robots = [u for u in units if u["kind"] != "avatar"]
    active_combat = [u for u in robots if kinds_rules[u["kind"]]["attack"] > 0 and u["energy"] > 0]
    scouts = [u for u in robots if u["kind"] == "scout"]

    vis_enemies = obs["enemies"]
    active_vis_enemies = [e for e in vis_enemies if not e.get("stopped") and e.get("stunned", 0) == 0]

    # Candidate neighborhood around our own units for fast early-exit BFS
    unit_neighborhood: set[tuple[int, int]] = set()
    for u in units:
        ux, uy = u["x"], u["y"]
        if 0 <= ux < w and 0 <= uy < h and rows[uy][ux] != "#":
            unit_neighborhood.add((ux, uy))
        for _, dx, dy in DIRS:
            nx, ny = ux + dx, uy + dy
            if 0 <= nx < w and 0 <= ny < h and rows[ny][nx] != "#":
                unit_neighborhood.add((nx, ny))

    # 1. Zone Distance Fields
    zx0, zy0, zx1, zy1 = target_zone["x0"], target_zone["y0"], target_zone["x1"], target_zone["y1"]
    z_margin_x = 2 if zx1 - zx0 >= 8 else (1 if zx1 - zx0 >= 4 else 0)
    z_margin_y = 2 if zy1 - zy0 >= 8 else (1 if zy1 - zy0 >= 4 else 0)
    ix0, ix1 = zx0 + z_margin_x, zx1 - z_margin_x
    iy0, iy1 = zy0 + z_margin_y, zy1 - z_margin_y
    zone_floors = [
        (x, y)
        for y in range(iy0, iy1 + 1)
        for x in range(ix0, ix1 + 1)
        if 0 <= x < w and 0 <= y < h and rows[y][x] != "#"
    ]
    if not zone_floors:
        zone_floors = [
            (x, y)
            for y in range(zy0, zy1 + 1)
            for x in range(zx0, zx1 + 1)
            if 0 <= x < w and 0 <= y < h and rows[y][x] != "#"
        ]
    dist_target_zone = multi_bfs(rows, zone_floors, w, h, needed=unit_neighborhood, max_d=75)
    dist_from_avatar = multi_bfs(rows, [apos], w, h, max_d=40)

    # 2. Choose ONE Cohesive Squad Rally Point inside `target_zone`
    usable_zone_chargers = [
        c for c in state["chargers"]
        if (
            in_rect(target_zone, c)
            or any(in_rect(target_zone, (c[0] + dx, c[1] + dy)) and rows[c[1] + dy][c[0] + dx] != "#" for _, dx, dy in DIRS if 0 <= c[0] + dx < w and 0 <= c[1] + dy < h)
        )
        and all(manhattan(c, (e["x"], e["y"])) > 4 for e in active_vis_enemies)
    ]
    z_center = ((zx0 + zx1) // 2, (zy0 + zy1) // 2)
    if usable_zone_chargers:
        rally_point = min(usable_zone_chargers, key=lambda c: (dist_from_avatar.get(c, manhattan(c, apos)), manhattan(c, z_center), c))
    else:
        rally_point = min(zone_floors, key=lambda c: (manhattan(c, z_center), dist_from_avatar.get(c, manhattan(c, apos)), c)) if zone_floors else apos

    dist_to_rally = multi_bfs(rows, [rally_point], w, h, needed=unit_neighborhood, max_d=75)

    all_chargers = [
        c for c in state["chargers"]
        if all(manhattan(c, (e["x"], e["y"])) > 4 for e in active_vis_enemies)
    ]
    in_cur_chargers = [c for c in all_chargers if in_rect(cur_zone, c)]
    nearby_cur_chargers = [
        c for c in in_cur_chargers
        if dist_from_avatar.get(c, 99) <= 8
        and zone_info["state"] != "shrinking"
        and (zone_info.get("shrink_starts_in") or 99) >= 12
    ]
    charger_targets = list(set(usable_zone_chargers + nearby_cur_chargers)) or in_cur_chargers
    any_need_charger = any(r["energy"] <= 115 for r in robots)
    dist_to_chargers = (
        multi_bfs(rows, charger_targets, w, h, needed=unit_neighborhood, max_d=75)
        if (charger_targets and any_need_charger)
        else {}
    )

    # 3. Threat evaluation helper
    threat_cache: dict[tuple[int, int], tuple[int, int]] = {}

    def get_threat(cell: tuple[int, int]) -> tuple[int, int]:
        res = threat_cache.get(cell)
        if res is not None:
            return res
        cx, cy = cell
        imm = 0
        nxt_t = 0
        for e in vis_enemies:
            if e.get("stopped"):
                continue
            ekind = e["kind"]
            ex, ey = e["x"], e["y"]
            stunned = e.get("stunned", 0) > 0
            if ekind == "avatar":
                atk = avatar_rules["attack"]
                d = abs(cx - ex) + abs(cy - ey)
                if d <= 1 and not stunned:
                    imm += atk
                if d <= 2:
                    nxt_t += atk
            elif ekind == "ranged":
                atk = kinds_rules["ranged"]["attack"]
                rng = kinds_rules["ranged"]["range"]
                if not stunned and sees(rows, (ex, ey), cell, rng):
                    imm += atk
                    nxt_t += atk
                elif within((ex, ey), cell, rng + 1.5):
                    nxt_t += atk
            elif ekind == "melee":
                atk = kinds_rules["melee"]["attack"]
                rng = kinds_rules["melee"]["range"]
                d2 = (cx - ex) ** 2 + (cy - ey) ** 2
                if not stunned:
                    hit_now = sees(rows, (ex, ey), cell, rng)
                    if not hit_now and d2 <= 8:
                        for _, dx, dy in DIRS:
                            nx, ny = ex + dx, ey + dy
                            if 0 <= nx < w and 0 <= ny < h and rows[ny][nx] != "#":
                                if sees(rows, (nx, ny), cell, rng):
                                    hit_now = True
                                    break
                    if not hit_now and d2 <= 16 and turn >= state["enemy_blink_ready"].get(e["id"], 0):
                        if sees(rows, (ex, ey), cell, 4.0):
                            hit_now = True
                    if hit_now:
                        imm += atk
                if d2 <= 13:
                    nxt_t += atk
            elif ekind == "scout":
                if not stunned and turn >= state["enemy_pulse_ready"].get(e["id"], 0):
                    if sees(rows, (ex, ey), cell, 3.0):
                        imm += 1
        threat_cache[cell] = (imm, nxt_t)
        return imm, nxt_t

    def zone_urgent(u: dict, margin: int = 6) -> bool:
        pos = (u["x"], u["y"])
        if not in_rect(cur_zone, pos):
            return True
        if nxt_zone is None:
            return False
        d = dist_target_zone.get(pos, 99)
        if d == 0:
            return False
        starts_in = zone_info.get("shrink_starts_in")
        if starts_in is not None and d + margin >= starts_in:
            return True
        if zone_info["state"] == "shrinking":
            if d + margin >= max(1, (zone_info.get("shrink_ends_in") or 0) // 2):
                return True
            if (
                (cur_zone["x0"] < nxt_zone["x0"] and pos[0] <= cur_zone["x0"] + 2)
                or (cur_zone["x1"] > nxt_zone["x1"] and pos[0] >= cur_zone["x1"] - 2)
                or (cur_zone["y0"] < nxt_zone["y0"] and pos[1] <= cur_zone["y0"] + 2)
                or (cur_zone["y1"] > nxt_zone["y1"] and pos[1] >= cur_zone["y1"] - 2)
            ):
                return True
        return False

    orders: dict[str, dict] = {}
    locked_positions: dict[str, tuple[int, int]] = {}

    # 4. Scout Pulse Check
    pulsed_enemies: set[str] = set()
    for sc in scouts:
        sid = sc["id"]
        if sc["energy"] == 0 or sc.get("stunned", 0) > 0:
            locked_positions[sid] = (sc["x"], sc["y"])
            orders[sid] = {}
            continue
        spos = (sc["x"], sc["y"])
        p_cfg = kinds_rules["scout"].get("pulse")
        if (
            p_cfg
            and sc.get("pulse_ready_in", 1) == 0
            and sc["energy"] >= p_cfg["energy"]
            and in_rect(cur_zone, spos)
        ):
            in_rad = [e for e in vis_enemies if sees(rows, spos, (e["x"], e["y"]), p_cfg["radius"])]
            stun_cands = [e for e in in_rad if not e.get("stopped") and e.get("stunned", 0) == 0]
            lethal_cand = any(e["hp"] <= p_cfg["damage"] for e in in_rad)
            combat_engaged = any(
                e["kind"] in ("melee", "ranged", "avatar")
                and any(manhattan((c["x"], c["y"]), (e["x"], e["y"])) <= 5 for c in active_combat)
                for e in stun_cands
            )
            avatar_threatened = any(manhattan(apos, (e["x"], e["y"])) <= 4 for e in stun_cands)
            if len(stun_cands) >= 2 or lethal_cand or combat_engaged or avatar_threatened:
                orders[sid] = {"pulse": True}
                locked_positions[sid] = spos
                for e in in_rad:
                    pulsed_enemies.add(e["id"])

    # 5. Avatar Repair & Immediate Safety
    a_imm, _ = get_threat(apos)
    ongoing_rep = avatar.get("repair")
    adj_enemies = [e for e in vis_enemies if manhattan(apos, (e["x"], e["y"])) <= 1]

    if avatar.get("stunned", 0) > 0:
        locked_positions[avatar["id"]] = apos
        orders[avatar["id"]] = {}
    elif adj_enemies and any(e["hp"] <= avatar_rules["attack"] for e in adj_enemies) and in_rect(cur_zone, apos):
        target_e = min(
            (e for e in adj_enemies if e["hp"] <= avatar_rules["attack"]),
            key=lambda e: (e["kind"] != "avatar", e["hp"], e["id"]),
        )
        orders[avatar["id"]] = {"attack": target_e["id"]}
        locked_positions[avatar["id"]] = apos
    elif ongoing_rep and in_rect(cur_zone, apos) and a_imm == 0 and not zone_urgent(avatar, margin=7):
        rep_id = ongoing_rep["robot"]
        rep_u = unit_by_id.get(rep_id)
        if rep_u is not None and manhattan(apos, (rep_u["x"], rep_u["y"])) == 1:
            rpos = (rep_u["x"], rep_u["y"])
            if get_threat(rpos)[0] == 0 and in_rect(cur_zone, rpos):
                orders[avatar["id"]] = {"repair": rep_id}
                locked_positions[avatar["id"]] = apos
                locked_positions[rep_id] = rpos
                r_stats = kinds_rules[rep_u["kind"]]
                if r_stats["attack"] > 0 and rep_u["energy"] > 0 and rep_u.get("stunned", 0) == 0:
                    r_targets = [e for e in vis_enemies if sees(rows, rpos, (e["x"], e["y"]), r_stats["range"])]
                    if r_targets:
                        best_rt = min(r_targets, key=lambda e: (e["kind"] != "avatar", e.get("stopped", False), e["hp"], e["id"]))
                        orders[rep_id] = {"attack": best_rt["id"]}
                if rep_id not in orders and rep_u["energy"] > 0 and rep_u.get("stunned", 0) == 0:
                    if rep_u["energy"] + 15 <= rep_u["max_energy"] and any(manhattan(rpos, c) <= 1 for c in state["chargers"]):
                        orders[rep_id] = {"charge": True}
                if rep_id not in orders:
                    orders[rep_id] = {}

    if avatar["id"] not in orders and avatar["id"] not in locked_positions:
        if in_rect(cur_zone, apos) and a_imm == 0 and not zone_urgent(avatar, margin=7):
            adj_needy = []
            for r in robots:
                if r["id"] in orders:
                    continue
                rpos = (r["x"], r["y"])
                if manhattan(apos, rpos) == 1 and in_rect(cur_zone, rpos) and get_threat(rpos)[0] == 0:
                    need_rep = (
                        r["energy"] <= 45
                        or r["hp"] <= r["max_hp"] - 8
                        or (not vis_enemies and (r["hp"] < r["max_hp"] or r["energy"] <= r["max_energy"] - 35))
                    )
                    if need_rep:
                        adj_needy.append(r)
            if adj_needy:
                patient = min(adj_needy, key=lambda r: (r["energy"] > 20, r["energy"] > 45, r["hp"] / max(1, r["max_hp"]), r["energy"], r["id"]))
                pid = patient["id"]
                ppos = (patient["x"], patient["y"])
                orders[avatar["id"]] = {"repair": pid}
                locked_positions[avatar["id"]] = apos
                locked_positions[pid] = ppos
                p_stats = kinds_rules[patient["kind"]]
                if p_stats["attack"] > 0 and patient["energy"] > 0 and patient.get("stunned", 0) == 0:
                    p_targets = [e for e in vis_enemies if sees(rows, ppos, (e["x"], e["y"]), p_stats["range"])]
                    if p_targets:
                        best_pt = min(p_targets, key=lambda e: (e["kind"] != "avatar", e.get("stopped", False), e["hp"], e["id"]))
                        orders[pid] = {"attack": best_pt["id"]}
                if pid not in orders and patient["energy"] > 0 and patient.get("stunned", 0) == 0:
                    if patient["energy"] + 15 <= patient["max_energy"] and any(manhattan(ppos, c) <= 1 for c in state["chargers"]):
                        orders[pid] = {"charge": True}
                if pid not in orders:
                    orders[pid] = {}

    # 6. Stopped/stunned robots
    for r in robots:
        if r["id"] not in locked_positions and (r["energy"] == 0 or r.get("stunned", 0) > 0):
            locked_positions[r["id"]] = (r["x"], r["y"])
            orders[r["id"]] = {}

    # 7. Target Scoring & Focus Fire
    planned_dmg: dict[str, int] = {eid: 1 for eid in pulsed_enemies}

    def enemy_priority_score(e: dict) -> float:
        eid = e["id"]
        rem_hp = max(1, e["hp"] - planned_dmg.get(eid, 0))
        if e["hp"] <= planned_dmg.get(eid, 0):
            return -1000.0 - rem_hp
        score = 0.0
        if e["kind"] == "avatar":
            score += 130.0
            if rem_hp <= 15:
                score += 100.0
            if zone_info.get("sudden_death") or (zone_info.get("sudden_death_in") is not None and zone_info["sudden_death_in"] <= 30):
                score += 200.0
        elif e["kind"] == "ranged":
            score += 65.0
        elif e["kind"] == "melee":
            score += 60.0
        else:
            score += 20.0

        if e.get("stopped"):
            score -= 60.0
        if e.get("stunned", 0) > 0 or eid in pulsed_enemies:
            score += 15.0

        score += max(0.0, (50.0 - rem_hp) * 2.2)
        d_av = dist_from_avatar.get((e["x"], e["y"]), manhattan(apos, (e["x"], e["y"])))
        if d_av <= 6 and not e.get("stopped"):
            score += (7 - d_av) * 18.0
        return score

    # 8. Ranged Units (Shoot vs Move)
    for u in active_combat:
        uid = u["id"]
        if u["kind"] != "ranged" or uid in orders or uid in locked_positions:
            continue
        upos = (u["x"], u["y"])
        ustats = kinds_rules["ranged"]
        rng = ustats["range"]
        atk = ustats["attack"]

        if not in_rect(cur_zone, upos) or zone_urgent(u, margin=4):
            continue

        shootable = [e for e in vis_enemies if sees(rows, upos, (e["x"], e["y"]), rng)]
        if not shootable:
            if (
                u["energy"] + 20 <= u["max_energy"]
                and get_threat(upos)[0] == 0
                and any(manhattan(upos, c) <= 1 for c in state["chargers"])
            ):
                orders[uid] = {"charge": True}
                locked_positions[uid] = upos
            continue

        best_target = max(shootable, key=lambda e: (enemy_priority_score(e), -e["hp"]))
        rem_hp = best_target["hp"] - planned_dmg.get(best_target["id"], 0)
        can_kill_now = rem_hp <= atk

        adj_melee = [
            e for e in active_vis_enemies
            if e["kind"] == "melee"
            and e["id"] not in pulsed_enemies
            and (e["x"] - upos[0]) ** 2 + (e["y"] - upos[1]) ** 2 <= 5
        ]
        should_kite = False
        if adj_melee and not can_kill_now and u["hp"] <= 20:
            cur_imm = get_threat(upos)[0]
            for _, dx, dy in DIRS:
                nx, ny = upos[0] + dx, upos[1] + dy
                if 0 <= nx < w and 0 <= ny < h and rows[ny][nx] != "#" and in_rect(cur_zone, (nx, ny)):
                    if get_threat((nx, ny))[0] < cur_imm:
                        should_kite = True
                        break

        if not should_kite:
            orders[uid] = {"attack": best_target["id"]}
            locked_positions[uid] = upos
            planned_dmg[best_target["id"]] = planned_dmg.get(best_target["id"], 0) + atk

    # 9. Melee Blinks
    current_occupied = {(u["x"], u["y"]): u["id"] for u in units}
    for e in vis_enemies:
        current_occupied[(e["x"], e["y"])] = e["id"]

    for u in active_combat:
        uid = u["id"]
        if u["kind"] != "melee" or uid in orders or uid in locked_positions:
            continue
        b_cfg = kinds_rules["melee"].get("blink")
        if not b_cfg or u.get("blink_ready_in", 1) > 0 or u["energy"] < b_cfg["energy"] + 25:
            continue
        upos = (u["x"], u["y"])
        ustats = kinds_rules["melee"]
        rng = ustats["range"]
        atk = ustats["attack"]

        can_walk_hit = False
        for dname, dx, dy in (("STAY", 0, 0),) + DIRS:
            nx, ny = upos[0] + dx, upos[1] + dy
            if not (0 <= nx < w and 0 <= ny < h and rows[ny][nx] != "#"):
                continue
            if (nx, ny) != upos and (nx, ny) in locked_positions.values():
                continue
            if not in_rect(cur_zone, (nx, ny)):
                continue
            for e in vis_enemies:
                if not e.get("stopped") and sees(rows, (nx, ny), (e["x"], e["y"]), rng):
                    if (nx, ny) not in current_occupied or (nx, ny) == upos or (nx, ny) == (e["x"], e["y"]):
                        can_walk_hit = True
                        break
            if can_walk_hit:
                break

        best_blink = None
        best_blink_score = -1e9
        br = int(b_cfg["range"])
        for dy in range(-br, br + 1):
            ty = upos[1] + dy
            if not (0 <= ty < h):
                continue
            for dx in range(-br, br + 1):
                tx = upos[0] + dx
                if not (0 <= tx < w) or (dx == 0 and dy == 0):
                    continue
                if dx * dx + dy * dy > b_cfg["range"] ** 2:
                    continue
                if rows[ty][tx] == "#":
                    continue
                tcell = (tx, ty)
                if not sees(rows, upos, tcell, b_cfg["range"]):
                    continue
                path = line_cells(upos, tcell)
                spot = next((c for c in reversed(path) if c not in current_occupied), None)
                if spot is None or not in_rect(cur_zone, spot):
                    continue
                # Never blink too far away from avatar unless finishing off an avatar
                if dist_from_avatar.get(spot, 99) > 12:
                    continue
                if nxt_zone is not None and zone_urgent(u, margin=5) and dist_target_zone.get(spot, 99) > dist_target_zone.get(upos, 99):
                    continue
                struck_id = next(
                    (current_occupied[c] for c in path if c in current_occupied and not current_occupied[c].startswith(f"{obs['you']}-")),
                    None,
                )
                struck_e = next((e for e in vis_enemies if e["id"] == struck_id), None) if struck_id else None

                if struck_e is not None:
                    adj_high_value = any(
                        e["kind"] in ("avatar", "ranged") and sees(rows, spot, (e["x"], e["y"]), rng)
                        for e in vis_enemies
                    )
                    if can_walk_hit and not adj_high_value:
                        continue
                    sc = enemy_priority_score(struck_e) + 20.0
                    if adj_high_value:
                        sc += 35.0
                    sc -= dist_target_zone.get(spot, 0) * 1.5
                    imm_spot, _ = get_threat(spot)
                    if u["hp"] <= imm_spot:
                        sc -= 500.0
                    if sc > best_blink_score:
                        best_blink_score = sc
                        best_blink = (tcell, spot, struck_e)
                elif not can_walk_hit and vis_enemies and u["energy"] >= 80:
                    # Only gap-close blink if enemy is within squad engagement range (<= 10 from avatar)
                    close_enemies = [e for e in vis_enemies if dist_from_avatar.get((e["x"], e["y"]), 99) <= 10 and in_rect(cur_zone, (e["x"], e["y"]))]
                    if close_enemies:
                        top_e = max(close_enemies, key=enemy_priority_score)
                        epos = (top_e["x"], top_e["y"])
                        d_now = manhattan(upos, epos)
                        d_spot = manhattan(spot, epos)
                        if d_now >= 4 and d_now - d_spot >= 3:
                            sc = (d_now - d_spot) * 8.0 - dist_target_zone.get(spot, 0) * 2.0
                            imm_spot, _ = get_threat(spot)
                            if u["hp"] <= imm_spot:
                                sc -= 500.0
                            if sc > best_blink_score and sc >= 20.0:
                                best_blink_score = sc
                                best_blink = (tcell, spot, None)

        if best_blink is not None:
            tcell, spot, struck_e = best_blink
            orders[uid] = {"blink": [tcell[0], tcell[1]]}
            locked_positions[uid] = spot
            del current_occupied[upos]
            current_occupied[spot] = uid
            if struck_e is not None:
                planned_dmg[struck_e["id"]] = planned_dmg.get(struck_e["id"], 0) + atk

    # 10. Decide Squad Engagement Mode & BFS Fields
    # Engage enemies ONLY if they are inside cur_zone and within reasonable distance of our squad/rally,
    # OR if we are in the final zone / 2-player duel, OR if an enemy is threatening our avatar!
    alive_opponents = sum(1 for i, a in enumerate(obs["in"]) if a and i != obs["you"])
    aggressive_mode = (alive_opponents <= 2) or (zone_info["state"] == "final")
    max_engage_dist = 999 if aggressive_mode else 12

    engageable_enemies = [
        e for e in vis_enemies
        if in_rect(cur_zone, (e["x"], e["y"]))
        and (
            dist_from_avatar.get((e["x"], e["y"]), 99) <= max_engage_dist
            or dist_to_rally.get((e["x"], e["y"]), 99) <= 10
        )
    ]
    if not engageable_enemies and aggressive_mode:
        engageable_enemies = [
            e for e in state["enemies"].values()
            if in_rect(cur_zone, (e["x"], e["y"]))
        ]

    # If any enemy is close to our avatar (<= 7 steps), ALL combat units prioritize peeling for avatar!
    peel_enemies = [
        e for e in vis_enemies
        if not e.get("stopped") and dist_from_avatar.get((e["x"], e["y"]), 99) <= 7
    ]
    if peel_enemies:
        target_enemy_cells = [(e["x"], e["y"]) for e in peel_enemies]
    elif engageable_enemies:
        active_eng = [e for e in engageable_enemies if not e.get("stopped")] or engageable_enemies
        target_enemy_cells = [(e["x"], e["y"]) for e in active_eng]
    else:
        target_enemy_cells = []

    dist_to_enemies = multi_bfs(rows, target_enemy_cells, w, h, needed=unit_neighborhood, max_d=75) if target_enemy_cells else {}

    avatar_enemies = [(e["x"], e["y"]) for e in engageable_enemies if e["kind"] == "avatar"]
    dist_to_enemy_avatar = multi_bfs(rows, avatar_enemies, w, h, needed=unit_neighborhood, max_d=75) if avatar_enemies else {}

    # Scout-only exploration map (only computed when needed!)
    need_explore_bfs = (bool(scouts) and not vis_enemies) or (zone_info["state"] == "final" and not target_enemy_cells)
    unseen_in_zone = []
    if need_explore_bfs:
        unseen_in_zone = [
            (x, y)
            for y in range(zy0, zy1 + 1)
            for x in range(zx0, zx1 + 1)
            if 0 <= x < w and 0 <= y < h and seen[y][x] == 0
        ]
        if not unseen_in_zone and zone_info["state"] == "final":
            view = obs["view"]
            unseen_in_zone = [
                (x, y)
                for y in range(zy0, zy1 + 1)
                for x in range(zx0, zx1 + 1)
                if 0 <= x < w and 0 <= y < h and rows[y][x] != "#" and view[y][x] == " "
            ]
    dist_scout_explore = multi_bfs(rows, unseen_in_zone, w, h, needed=unit_neighborhood, max_d=75) if unseen_in_zone else {}

    if active_combat:
        cx = sum(u["x"] for u in active_combat) // len(active_combat)
        cy = sum(u["y"] for u in active_combat) // len(active_combat)
        squad_center = (cx, cy)
        dist_to_squad = multi_bfs(rows, [(u["x"], u["y"]) for u in active_combat], w, h, needed=unit_neighborhood, max_d=75) if vis_enemies else {}
    else:
        squad_center = apos
        dist_to_squad = dist_from_avatar

    remaining = [u for u in units if u["id"] not in orders and u["id"] not in locked_positions]

    def unit_move_priority(u: dict) -> tuple:
        pos = (u["x"], u["y"])
        kind = u["kind"]
        if kind == "avatar" and get_threat(pos)[0] > 0:
            return (0, 0, 0)
        if kind != "avatar" and bool(dist_to_chargers) and u["energy"] <= 90 and not vis_enemies:
            return (0, 1, u["energy"])
        if kind == "melee":
            return (1, dist_to_enemies.get(pos, 99), dist_to_rally.get(pos, 99))
        if kind == "ranged":
            return (2, dist_to_enemies.get(pos, 99), dist_to_rally.get(pos, 99))
        if kind == "avatar":
            return (3, dist_to_rally.get(pos, 99), 0)
        return (4, dist_to_rally.get(pos, 99), 0)

    remaining.sort(key=unit_move_priority)

    stationary_cells: set[tuple[int, int]] = set(locked_positions.values())
    enemy_pos_map: dict[tuple[int, int], dict] = {(e["x"], e["y"]): e for e in vis_enemies}
    claimed_step1: set[tuple[int, int]] = set(stationary_cells)
    moved_from: dict[tuple[int, int], tuple[int, int]] = {}
    yield_requests: set[tuple[int, int]] = set()
    used_chargers: set[tuple[int, int]] = set()

    def can_step_to(start: tuple[int, int], nxt: tuple[int, int], is_melee_chase: bool = False) -> bool:
        if nxt == start:
            return nxt not in claimed_step1
        if not (0 <= nxt[0] < w and 0 <= nxt[1] < h) or rows[nxt[1]][nxt[0]] == "#":
            return False
        if nxt in claimed_step1:
            return False
        cur = nxt
        while cur in moved_from:
            cur = moved_from[cur]
            if cur == start:
                return False
        if any((u["x"], u["y"]) == nxt and u["id"] not in orders and (u["x"], u["y"]) not in moved_from for u in units):
            return False
        if nxt in enemy_pos_map:
            e = enemy_pos_map[nxt]
            if is_melee_chase and not e.get("stopped") and e.get("stunned", 0) == 0:
                return True
            return False
        return True

    for u in remaining:
        uid = u["id"]
        kind = u["kind"]
        upos = (u["x"], u["y"])

        # Opportunistic / Needed Charging when beside an available charger (at most 1 robot per charger!)
        if kind != "avatar":
            need_charge = (
                u["energy"] <= 110
                or (not vis_enemies and u["energy"] + 20 <= u["max_energy"])
            )
            avail_c = next(
                (c for c in state["chargers"] if manhattan(upos, c) <= 1 and c not in used_chargers),
                None,
            )
            if (
                need_charge
                and in_rect(cur_zone, upos)
                and get_threat(upos)[0] == 0
                and avail_c is not None
                and upos not in claimed_step1
            ):
                orders[uid] = {"charge": True}
                locked_positions[uid] = upos
                claimed_step1.add(upos)
                used_chargers.add(avail_c)
                continue

        candidates: list[tuple[str | None, tuple[int, int]]] = []
        if can_step_to(upos, upos):
            candidates.append((None, upos))
        for dname, dx, dy in DIRS:
            nxt = (upos[0] + dx, upos[1] + dy)
            if can_step_to(upos, nxt, is_melee_chase=(kind == "melee")):
                candidates.append((dname, nxt))

        if not candidates:
            orders[uid] = {}
            continue

        urgent_z = zone_urgent(u, margin=8 if kind == "avatar" else 5)
        d_ch_here = dist_to_chargers.get(upos, 99) if dist_to_chargers else 99
        # Seek charger only if a safe charger is reachable (<= 9 steps in combat, <= 16 out of combat)
        low_energy = (
            kind != "avatar"
            and bool(dist_to_chargers)
            and (
                (u["energy"] <= 45 and d_ch_here <= 9)
                or (not engageable_enemies and u["energy"] <= 115 and d_ch_here <= 16)
            )
        )
        need_repair = (
            kind != "avatar"
            and (
                u["hp"] * 5 <= u["max_hp"] * 2
                or (u["energy"] <= 45 and not low_energy)
                or (not engageable_enemies and u["hp"] < u["max_hp"] and dist_from_avatar.get(upos, 99) <= 10)
            )
        )

        # Check if an unscheduled teammate is standing on a tile that strictly improves our main goal
        blocked_by_ally = False
        for _, dx, dy in DIRS:
            bnxt = (upos[0] + dx, upos[1] + dy)
            if not (0 <= bnxt[0] < w and 0 <= bnxt[1] < h) or rows[bnxt[1]][bnxt[0]] == "#":
                continue
            if any((ally["x"], ally["y"]) == bnxt and ally["id"] not in orders and bnxt not in moved_from for ally in units):
                wants_tile = False
                if not in_rect(cur_zone, upos) or urgent_z:
                    wants_tile = dist_target_zone.get(bnxt, 99) < dist_target_zone.get(upos, 99)
                elif low_energy:
                    wants_tile = dist_to_chargers.get(bnxt, 99) < dist_to_chargers.get(upos, 99)
                elif dist_to_enemies and kind in ("melee", "ranged"):
                    wants_tile = dist_to_enemies.get(bnxt, 99) < dist_to_enemies.get(upos, 99)
                else:
                    wants_tile = dist_to_rally.get(bnxt, 99) < dist_to_rally.get(upos, 99)
                if wants_tile:
                    yield_requests.add(bnxt)
                    blocked_by_ally = True

        best_cand = None
        best_score = -1e18
        best_attack_id = None

        for dname, nxt in candidates:
            sc = 0.0
            atk_id = None

            # 1. Zone safety
            if not in_rect(cur_zone, nxt):
                sc -= 8000.0 + dist_target_zone.get(nxt, 50) * 150.0
            elif urgent_z:
                sc -= dist_target_zone.get(nxt, 50) * 250.0
            else:
                sc -= dist_target_zone.get(nxt, 0) * 4.0

            imm_dmg, nxt_dmg = get_threat(nxt)
            d_av = dist_from_avatar.get(nxt, manhattan(nxt, apos))

            # Corridor anti-deadlock & charger vacating vs standing still energy conservation
            if dname is None:
                if upos in yield_requests:
                    sc -= 140.0
                elif blocked_by_ally:
                    sc -= 18.0
                elif (
                    kind != "avatar"
                    and u["energy"] >= 175
                    and any(manhattan(upos, c) <= 1 for c in state["chargers"])
                    and any(r["energy"] <= 130 and r["id"] != uid for r in robots)
                ):
                    sc -= 35.0
                elif kind != "avatar":
                    sc += 2.5

            if kind == "melee":
                rng = kinds_rules["melee"]["range"]
                if nxt in enemy_pos_map:
                    e_occ = enemy_pos_map[nxt]
                    if sees(rows, upos, nxt, rng):
                        atk_id = e_occ["id"]
                        sc += enemy_priority_score(e_occ) * 3.0 + 40.0
                else:
                    reach_e = [e for e in vis_enemies if sees(rows, nxt, (e["x"], e["y"]), rng)]
                    if reach_e:
                        best_e = max(reach_e, key=lambda e: (enemy_priority_score(e), -e["hp"]))
                        atk_id = best_e["id"]
                        sc += enemy_priority_score(best_e) * 3.0 + 45.0
                        if manhattan(nxt, (best_e["x"], best_e["y"])) == 1:
                            sc += 12.0

                if low_energy and not atk_id:
                    sc -= dist_to_chargers.get(nxt, 50) * 30.0
                elif need_repair and not atk_id:
                    sc -= abs(d_av - 1) * 30.0
                    sc -= imm_dmg * 20.0
                elif dist_to_enemies:
                    d_e = dist_to_enemies.get(nxt, 50)
                    sc -= d_e * 15.0
                    if dist_to_enemy_avatar and dist_to_enemy_avatar.get(nxt, 99) <= d_e + 3:
                        sc -= dist_to_enemy_avatar.get(nxt, 50) * 6.0
                    if not aggressive_mode and not atk_id and d_av > 7:
                        sc -= (d_av - 7) * 22.0
                elif zone_info["state"] == "final" and dist_scout_explore:
                    # In final zone, sweep as a tight group!
                    sc -= dist_scout_explore.get(nxt, 50) * 10.0
                    sc -= max(0, d_av - 5) * 8.0
                else:
                    # Cohesive formation at rally_point, staying within 4 steps of avatar when marching!
                    d_r = dist_to_rally.get(nxt, 50)
                    if d_r > 2:
                        sc -= d_r * 12.0
                    else:
                        sc -= d_r * 0.5
                    if in_rect(cur_zone, upos) and not urgent_z and d_av > 4:
                        sc -= (d_av - 4) * 18.0

                if u["hp"] <= imm_dmg:
                    sc -= 1000.0
                else:
                    sc -= imm_dmg * 1.5

            elif kind == "ranged":
                rng = kinds_rules["ranged"]["range"]
                if low_energy:
                    sc -= dist_to_chargers.get(nxt, 50) * 30.0
                elif need_repair:
                    sc -= abs(d_av - 1) * 30.0
                    sc -= imm_dmg * 20.0
                elif dist_to_enemies:
                    can_see_any = any(sees(rows, nxt, (e["x"], e["y"]), rng) for e in vis_enemies)
                    if can_see_any:
                        sc += 45.0
                    d_e = dist_to_enemies.get(nxt, 50)
                    if d_e < 3:
                        sc -= (3 - d_e) * 25.0
                    else:
                        sc -= d_e * 12.0
                    if not aggressive_mode and d_av > 7:
                        sc -= (d_av - 7) * 20.0
                elif zone_info["state"] == "final" and dist_scout_explore:
                    sc -= dist_scout_explore.get(nxt, 50) * 10.0
                    sc -= max(0, d_av - 4) * 8.0
                else:
                    d_r = dist_to_rally.get(nxt, 50)
                    if d_r > 2:
                        sc -= d_r * 12.0
                    else:
                        sc -= d_r * 0.5
                    if in_rect(cur_zone, upos) and not urgent_z and d_av > 4:
                        sc -= (d_av - 4) * 18.0

                sc -= imm_dmg * 12.0 + nxt_dmg * 3.0
                if u["hp"] <= imm_dmg:
                    sc -= 1000.0

            elif kind == "avatar":
                sc -= imm_dmg * 200.0 + nxt_dmg * 50.0
                # Count open neighbors so avatar NEVER walks into a dead-end corner when enemies are near!
                open_nb = sum(
                    1 for _, dx, dy in DIRS
                    if 0 <= nxt[0] + dx < w and 0 <= nxt[1] + dy < h and rows[nxt[1] + dy][nxt[0] + dx] != "#"
                )
                if open_nb <= 1:
                    sc -= 80.0
                elif open_nb == 2 and vis_enemies:
                    sc -= 15.0

                # If enemies are visible, avatar wants to stay behind active_combat (close to allies, far from enemies)
                if vis_enemies and active_combat:
                    d_ally = dist_to_squad.get(nxt, 50)
                    if d_ally < 1:
                        sc -= 10.0
                    elif d_ally > 3:
                        sc -= (d_ally - 3) * 25.0
                    for e in vis_enemies:
                        if not e.get("stopped"):
                            de = manhattan(nxt, (e["x"], e["y"]))
                            if de <= 7:
                                sc += de * 14.0
                else:
                    stopped_or_hurt = [
                        r for r in robots
                        if (r["energy"] <= 25 or r["hp"] * 2 <= r["max_hp"])
                        and in_rect(cur_zone, (r["x"], r["y"]))
                        and get_threat((r["x"], r["y"]))[0] == 0
                    ]
                    if stopped_or_hurt and imm_dmg == 0 and not urgent_z:
                        nearest_r = min(stopped_or_hurt, key=lambda r: (r["energy"] > 20, manhattan(nxt, (r["x"], r["y"]))))
                        d_r = manhattan(nxt, (nearest_r["x"], nearest_r["y"]))
                        sc -= abs(d_r - 1) * 55.0
                    elif zone_info["state"] == "final" and not active_combat and dist_scout_explore:
                        sc -= dist_scout_explore.get(nxt, 50) * 10.0
                    else:
                        d_r = dist_to_rally.get(nxt, 50)
                        if d_r > 2:
                            sc -= d_r * 12.0
                        else:
                            sc -= d_r * 0.5

            elif kind == "scout":
                sc -= imm_dmg * 50.0 + nxt_dmg * 15.0
                if low_energy:
                    sc -= dist_to_chargers.get(nxt, 50) * 25.0
                elif need_repair:
                    sc -= abs(d_av - 1) * 25.0
                elif vis_enemies:
                    d_e = dist_to_enemies.get(nxt, 50) if dist_to_enemies else min(manhattan(nxt, (e["x"], e["y"])) for e in vis_enemies)
                    if u.get("pulse_ready_in", 1) <= 1 and u["energy"] >= 25 and u["hp"] > 6:
                        sc -= abs(d_e - 2) * 15.0
                    else:
                        sc -= abs(d_e - 6) * 12.0
                    sc -= max(0, d_av - 8) * 10.0
                elif dist_scout_explore and (d_av <= 12 or not usable_zone_chargers):
                    sc -= dist_scout_explore.get(nxt, 50) * 10.0
                else:
                    sc -= dist_to_rally.get(nxt, 50) * 10.0

            if sc > best_score:
                best_score = sc
                best_cand = (dname, nxt)
                best_attack_id = atk_id

        if best_cand is not None:
            dname, nxt = best_cand
            order: dict = {}
            if dname is not None:
                steps_list = [dname]
                if u.get("steps", 1) >= 2 and nxt not in enemy_pos_map:
                    best_d2 = None
                    best_s2 = best_score
                    for d2, dx2, dy2 in DIRS:
                        nxt2 = (nxt[0] + dx2, nxt[1] + dy2)
                        if not (0 <= nxt2[0] < w and 0 <= nxt2[1] < h) or rows[nxt2[1]][nxt2[0]] == "#":
                            continue
                        if nxt2 in claimed_step1 or nxt2 in enemy_pos_map or not in_rect(cur_zone, nxt2):
                            continue
                        imm2, nxt_t2 = get_threat(nxt2)
                        s2 = -imm2 * 50.0 - nxt_t2 * 15.0 - dist_target_zone.get(nxt2, 0) * 4.0
                        if low_energy:
                            s2 -= dist_to_chargers.get(nxt2, 50) * 25.0
                        elif need_repair:
                            s2 -= abs(dist_from_avatar.get(nxt2, 50) - 1) * 25.0
                        elif vis_enemies:
                            d_e2 = dist_to_enemies.get(nxt2, 50) if dist_to_enemies else min(manhattan(nxt2, (e["x"], e["y"])) for e in vis_enemies)
                            if u.get("pulse_ready_in", 1) <= 1 and u["energy"] >= 25 and u["hp"] > 6:
                                s2 -= abs(d_e2 - 2) * 15.0
                            else:
                                s2 -= abs(d_e2 - 6) * 12.0
                            s2 -= max(0, dist_from_avatar.get(nxt2, 0) - 8) * 10.0
                        elif dist_scout_explore and dist_from_avatar.get(nxt2, 0) <= 12:
                            s2 -= dist_scout_explore.get(nxt2, 50) * 10.0
                        else:
                            s2 -= dist_to_rally.get(nxt2, 50) * 10.0
                        if s2 > best_s2:
                            best_s2 = s2
                            best_d2 = d2
                    if best_d2 is not None:
                        steps_list.append(best_d2)
                order["move"] = steps_list
                if nxt not in enemy_pos_map:
                    claimed_step1.add(nxt)
                    moved_from[upos] = nxt
                else:
                    claimed_step1.add(upos)
            else:
                claimed_step1.add(upos)

            if best_attack_id is not None:
                order["attack"] = best_attack_id
                atk = kinds_rules[kind]["attack"]
                planned_dmg[best_attack_id] = planned_dmg.get(best_attack_id, 0) + atk

            orders[uid] = order
        else:
            claimed_step1.add(upos)
            orders[uid] = {}

    return orders


def fallback_step(obs: dict, memory: dict | None) -> tuple[dict, dict | None]:
    me = next((u for u in obs["units"] if u["id"] == obs["me"]), None)
    if me is None or me["energy"] == 0 or me.get("stunned", 0) > 0:
        return {}, memory
    here = (me["x"], me["y"])
    stats = obs["rules"]["avatar"] if me["kind"] == "avatar" else obs["rules"]["kinds"][me["kind"]]
    if stats["attack"] > 0:
        reach = stats["range"]
        targets = [e for e in obs["enemies"] if within(here, (e["x"], e["y"]), reach)]
        if targets:
            return {"attack": min(targets, key=lambda e: (e["hp"], e["id"]))["id"]}, memory
    return {}, memory


def step(obs: dict, memory: dict | None, team: dict) -> tuple[dict, dict | None]:
    me_id = obs["me"]
    units = obs["units"]
    if units and units[0]["id"] == me_id:
        if memory is None:
            memory = init_state(obs["width"], obs["height"])
        orders = plan_turn(obs, memory)
        team["turn"] = obs["turn"]
        team["orders"] = orders
        return orders.get(me_id, {}), memory

    if team.get("turn") == obs["turn"] and "orders" in team:
        return team["orders"].get(me_id, {}), memory

    return fallback_step(obs, memory)
