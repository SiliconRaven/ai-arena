"""Scout: the team's eyes and the stun. Pulses enemies in its radius (the stun voids
their next turn), stays out of everyone's reach, and explores the unknown when nothing
is in sight."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common as C


def pulse_targets(obs, team, me, rows):
    stats = obs["rules"]["kinds"]["scout"]["pulse"]
    turn = obs["turn"]
    last = team.setdefault("stunned_at", {})
    out = []
    for e in C.fresh_enemies(team, turn, 1):
        if e.get("st", 0):
            continue
        if turn - last.get(e["id"], -99) < 5:
            continue
        ep = (e["x"], e["y"])
        if C.dist2((me["x"], me["y"]), ep) <= stats["radius"] ** 2 + 1e-9 and C.line_visible(rows, (me["x"], me["y"]), ep):
            out.append(e)
    return out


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
        stats = obs["rules"]["kinds"]["scout"]
        pulse = stats["pulse"]
        enemies = C.fresh_enemies(team, turn, 1)
        av = C.avatar_unit(obs)
        centre = C.pack_centre(obs)
        zone = obs["zone"]["next"] or obs["zone"]["current"]
        own_blocked = set(u["y"] * w + u["x"] for u in obs["units"] if u["id"] != me["id"])
        enemy_blocked = set(e["y"] * w + e["x"] for e in enemies)
        steps = me.get("steps", 2)

        # Stun anything around us: an enemy avatar or a melee in our melee's face is best.
        if me.get("pulse_ready_in", 1) == 0 and me["energy"] >= pulse["energy"] + 25:
            hits = pulse_targets(obs, team, me, rows)
            good = [e for e in hits if e["kind"] in ("avatar", "melee")]
            if good or len(hits) >= 2:
                for e in hits:
                    team["stunned_at"][e["id"]] = turn
                return {"pulse": True}, memory

        # Stay out of reach: at least 5 from melee/avatars (blink reaches 4), 6 from ranged.
        threat = None
        for e in enemies:
            need = 6 if e["kind"] == "ranged" else 5
            if C.dist2(here, (e["x"], e["y"])) < need * need:
                threat = e
                break
        if threat is not None:
            tp = (threat["x"], threat["y"])
            best, bscore = None, None
            for name, dx, dy in C.DIR_ITEMS:
                c = (here[0] + dx, here[1] + dy)
                if not C.passable(rows, w, h, c[0], c[1]) or c[1] * w + c[0] in own_blocked | enemy_blocked:
                    continue
                score = C.dist2(c, tp)
                score += min(64, C.dist2(c, centre)) * 0.02
                if C.in_zone(c, zone):
                    score += 5
                if bscore is None or score > bscore:
                    best, bscore = name, score
            if best:
                return {"move": [best]}, memory

        # Nothing threatening: escort the pack (stay behind it, away from any enemy) or explore.
        if enemies:
            e = min(enemies, key=lambda e: C.dist2(here, (e["x"], e["y"])))
            dx, dy = centre[0] - e["x"], centre[1] - e["y"]
            n = max(1, abs(dx) + abs(dy))
            goal = (int(centre[0] + dx * 4 / n), int(centre[1] + dy * 4 / n))
            if C.passable(rows, w, h, goal[0], goal[1]):
                mv = C.move_order(w, h, rows, obs, me, enemies, goal, steps)
                if mv:
                    return mv, memory

        # Low energy: head for a charger.
        if me["energy"] <= 90:
            charger = C.claim_charger(obs, team, me["id"], here)
            if charger is not None:
                if C.walk_dist(here, charger) <= 1 and me["energy"] + obs["rules"]["charger"]["rate"] <= me["max_energy"]:
                    return {"charge": True}, memory
                mv = C.move_order(w, h, rows, obs, me, enemies, charger, steps)
                if mv:
                    return mv, memory

        # Explore toward the nearest unknown cell (inside the zone if possible).
        frontier, frontier_zone = [], []
        for y in range(max(0, centre[1] - 16), min(h, centre[1] + 16)):
            row = rows[y]
            for x in range(max(0, centre[0] - 16), min(w, centre[0] + 16)):
                if row[x] != ".":
                    continue
                unk = False
                for _, dx, dy in C.DIR_ITEMS:
                    nx, ny = x + dx, y + dy
                    if 0 <= nx < w and 0 <= ny < h and rows[ny][nx] == " ":
                        unk = True
                        break
                if unk:
                    (frontier_zone if C.in_zone((x, y), zone) else frontier).append(y * w + x)
        goals = set(frontier_zone) or set(frontier)
        if goals:
            gi = min(goals, key=lambda g: C.walk_dist(here, (g % w, g // w)))
            mv = C.move_order(w, h, rows, obs, me, enemies, (gi % w, gi // w), steps)
            if mv:
                return mv, memory

        # Otherwise hover near the pack's charger.
        anchor = team.get("anchor") or C.zone_anchor(obs, team)
        if C.walk_dist(here, anchor) > 3:
            mv = C.move_order(w, h, rows, obs, me, enemies, anchor, steps)
            if mv:
                return mv, memory
        return {}, memory
    except BaseException:
        import traceback; traceback.print_exc()
        return {}, memory if isinstance(memory, dict) else {}
