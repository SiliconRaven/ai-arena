"""Melee: the squad's fists. Walks in, moves and attacks in one turn, dashes (blink) at
enemies it cannot walk to, retreats to the avatar when badly hurt, charges when low on
energy, rallies by the zone's charger otherwise."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common as C

OFFSETS = [(2, 0), (-2, 0), (0, 2), (0, -2), (2, 2), (-2, 2), (2, -2), (-2, -2), (3, 0), (0, 3), (-3, 0), (0, -3), (1, 2), (-1, 2), (1, -2), (-1, -2)]


def attack_order(obs, team, me, rows, w, h, blocked_idx, focus_id):
    """Best move+attack this turn, or None."""
    stats = obs["rules"]["kinds"]["melee"]
    reach = stats["range"] * stats["range"]
    here = (me["x"], me["y"])
    turn = obs["turn"]
    enemies = C.fresh_enemies(team, turn, 1)
    if not enemies:
        return None
    cells = [here]
    for _, dx, dy in C.DIR_ITEMS:
        c = (here[0] + dx, here[1] + dy)
        if C.passable(rows, w, h, c[0], c[1]) and c[1] * w + c[0] not in blocked_idx:
            cells.append(c)
    best = None
    for cell in cells:
        for e in enemies:
            ep = (e["x"], e["y"])
            if C.dist2(cell, ep) > reach + 1e-9:
                continue
            if not C.line_visible(rows, cell, ep):
                continue
            assigned = team.setdefault("assigned", {}).get(e["id"], 0)
            if assigned >= e["hp"]:
                continue
            is_focus = 1 if e["id"] == focus_id else 0
            key = (-is_focus, e["hp"] - assigned, C.dist2(cell, ep), 0 if cell == here else 1)
            if best is None or key < best[0]:
                best = (key, cell, e)
    if best is None:
        return None
    _, cell, e = best
    team["assigned"][e["id"]] = team["assigned"].get(e["id"], 0) + stats["attack"]
    order = {}
    if cell != here:
        dx, dy = cell[0] - here[0], cell[1] - here[1]
        for name, mx, my in C.DIR_ITEMS:
            if mx == dx and my == dy:
                order["move"] = [name]
                break
    order["attack"] = e["id"]
    return order


def try_blink(obs, team, me, rows, w, h, focus_id):
    stats = obs["rules"]["kinds"]["melee"]
    blink = stats.get("blink")
    if not blink or me.get("blink_ready_in", 1) != 0 or me["energy"] < blink["energy"] + 20:
        return None
    turn = obs["turn"]
    enemies = C.fresh_enemies(team, turn, 1)
    here = (me["x"], me["y"])
    mine = C.combat_units(obs)
    if not enemies:
        return None
    ranked = sorted(enemies, key=lambda e: (e["id"] != focus_id, C.dist2((e["x"], e["y"]), here)))
    for e in ranked:
        ep = (e["x"], e["y"])
        d2 = C.dist2(here, ep)
        if d2 <= 4 or d2 > blink["range"] * blink["range"] + 1e-9:
            continue
        if not C.line_visible(rows, here, ep):
            continue
        path = C.line_cells(here, ep)
        if any(rows[c[1]][c[0]] == "#" for c in path[:-1]):
            continue
        first = None
        for c in path:
            hit = [o for o in enemies if (o["x"], o["y"]) == c]
            if hit:
                first = hit[0]
                break
        if first is None or first["id"] != e["id"]:
            continue
        landing = None
        occ = {(u["x"], u["y"]) for u in obs["units"]}
        for c in reversed(path[:-1]):
            if rows[c[1]][c[0]] != "#" and c not in occ:
                landing = c
                break
        if landing is None:
            continue
        friends = sum(1 for u in mine if C.dist2((u["x"], u["y"]), ep) <= 36)
        foes = sum(1 for o in enemies if C.dist2((o["x"], o["y"]), ep) <= 36)
        if e["kind"] == "avatar" or friends >= foes or me["hp"] >= 30:
            return {"blink": [ep[0], ep[1]]}
    return None


def step(obs, memory, team):
    try:
        memory = memory or {}
        C.init_team(team, obs)
        C.update(obs, team)
        me = C.me_of(obs)
        if me is None:
            return {}, memory
        if me.get("stunned", 0) or me["energy"] == 0:
            return {}, memory
        w, h, rows = obs["width"], obs["height"], team["rows"]
        here = (me["x"], me["y"])
        turn = obs["turn"]
        focus = C.enemy_rec(team, team.get("focus")) if team.get("focus") else None
        if focus and turn - focus["t"] > 2:
            focus = None
        enemies = C.fresh_enemies(team, turn, 1)
        av = C.avatar_unit(obs)
        anchor = team.get("anchor") or C.zone_anchor(obs, team)
        own_blocked = set(u["y"] * w + u["x"] for u in obs["units"] if u["id"] != me["id"])
        fid = focus["id"] if focus else None

        engage = team.get("engage", False)
        lonely = sum(1 for u in obs["units"]
                     if u["kind"] in ("melee", "ranged") and u["id"] != me["id"]
                     and C.dist2((u["x"], u["y"]), here) <= 16) == 0
        near_enemy = min((C.dist2(here, (e["x"], e["y"])) for e in enemies), default=1 << 30)

        # Fight back whenever something is in reach (leaving melee range is not an escape),
        # but pull out of a lost multi-front brawl while still healthy enough to matter.
        adjacent_foes = sum(1 for e in enemies if C.dist2(here, (e["x"], e["y"])) <= 4)
        friends_near = sum(1 for u in obs["units"]
                           if u["kind"] in ("melee", "ranged") and u["id"] != me["id"]
                           and C.dist2((u["x"], u["y"]), here) <= 9)
        if enemies and me["energy"] >= 5 and not (
                adjacent_foes >= 2 and friends_near < adjacent_foes
                and me["hp"] <= me["max_hp"] * 0.8 and len({e["owner"] for e in enemies}) >= 1
                and not team.get("engage")):
            order = attack_order(obs, team, me, rows, w, h, own_blocked, fid)
            if order:
                return order, memory

        if me["hp"] <= 13 and near_enemy > 4:
            goal = (av["x"], av["y"]) if av else anchor
            mv = C.move_order(w, h, rows, obs, me, enemies, goal)
            if mv:
                return mv, memory

        foes_near = sum(1 for e in enemies if e["kind"] != "scout"
                        and C.dist2(here, (e["x"], e["y"])) <= 36)
        friends_near = sum(1 for u in obs["units"]
                           if u["kind"] in ("melee", "ranged") and u["id"] != me["id"]
                           and u.get("energy") and C.dist2(here, (u["x"], u["y"])) <= 36)
        outmatched = foes_near >= friends_near + 2 or (lonely and foes_near >= 1)
        if enemies and not engage and (lonely or outmatched):
            goal = (av["x"], av["y"]) if av else anchor
            mv = C.move_order(w, h, rows, obs, me, enemies, goal)
            if mv:
                return mv, memory

        if enemies and me["energy"] >= 8 and not outmatched:
            order = try_blink(obs, team, me, rows, w, h, fid)
            if order:
                return order, memory

        enemy_close = near_enemy <= 64
        if me["energy"] <= 55 and not enemy_close and not engage:
            charger = C.claim_charger(obs, team, me["id"], here)
            if charger is not None:
                if C.walk_dist(here, charger) <= 1 and me["energy"] + obs["rules"]["charger"]["rate"] <= me["max_energy"]:
                    return {"charge": True}, memory
                mv = C.move_order(w, h, rows, obs, me, enemies, charger)
                if mv:
                    return mv, memory

        if av is not None and me["hp"] <= me["max_hp"] * 0.7 and near_enemy > 49:
            goal = (av["x"], av["y"])
            if C.walk_dist(here, goal) <= 1:
                return {}, memory
            mv = C.move_order(w, h, rows, obs, me, enemies, goal)
            if mv:
                return mv, memory
        if False:
            goal = (av["x"], av["y"])
            if C.walk_dist(here, goal) <= 1:
                return {}, memory
            mv = C.move_order(w, h, rows, obs, me, enemies, goal)
            if mv:
                return mv, memory

        goal = None
        if focus is not None and (engage or (near_enemy <= 100 and not lonely)):
            goal = (focus["x"], focus["y"])
        elif enemies:
            e = min(enemies, key=lambda e: C.dist2(here, (e["x"], e["y"])))
            goal = (e["x"], e["y"])
        else:
            base = anchor if av is None or C.walk_dist((av["x"], av["y"]), anchor) > 6 else (anchor[0], anchor[1])
            base = anchor
            idx = 0
            for u in obs["units"]:
                if u["kind"] == "avatar":
                    continue
                if u["id"] == me["id"]:
                    break
                idx += 1
            off = OFFSETS[idx % len(OFFSETS)]
            cand = (base[0] + off[0], base[1] + off[1])
            goal = cand if C.passable(rows, w, h, cand[0], cand[1]) else base
        if goal:
            mv = C.move_order(w, h, rows, obs, me, enemies, goal)
            if mv:
                return mv, memory
        return {}, memory
    except BaseException:
        return {}, memory if isinstance(memory, dict) else {}
