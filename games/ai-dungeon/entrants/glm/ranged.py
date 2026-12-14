"""Ranged: shoots from range 5, keeps out of melee reach (kites one step back when an
enemy melee gets close), charges when low on energy, retreats to the avatar when hurt."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common as C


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
        stats = obs["rules"]["kinds"]["ranged"]
        reach = stats["range"] * stats["range"]
        focus = C.enemy_rec(team, team.get("focus")) if team.get("focus") else None
        if focus and turn - focus["t"] > 2:
            focus = None
        enemies = C.fresh_enemies(team, turn, 1)
        av = C.avatar_unit(obs)
        anchor = team.get("anchor") or C.zone_anchor(obs, team)
        own_blocked = set(u["y"] * w + u["x"] for u in obs["units"] if u["id"] != me["id"])
        enemy_blocked = set(e["y"] * w + e["x"] for e in enemies)
        zone = obs["zone"]["next"] or obs["zone"]["current"]

        if me["hp"] <= 10 and enemies and not any(C.dist2(here, (e["x"], e["y"])) <= 4 for e in enemies):
            goal = (av["x"], av["y"]) if av else anchor
            mv = C.move_order(w, h, rows, obs, me, enemies, goal)
            if mv:
                return mv, memory

        # Shoot anything in reach (the focus first, then the most wounded).
        targets = []
        for e in enemies:
            ep = (e["x"], e["y"])
            if C.dist2(here, ep) <= reach + 1e-9 and C.line_visible(rows, here, ep):
                assigned = team.setdefault("assigned", {}).get(e["id"], 0)
                if assigned < e["hp"]:
                    targets.append(e)
        close_melee = [e for e in enemies if e["kind"] == "melee"
                       and C.dist2(here, (e["x"], e["y"])) <= 9]
        if targets and not close_melee:
            e = min(targets, key=lambda e: (e["id"] != (focus["id"] if focus else None),
                                            e["hp"], C.dist2(here, (e["x"], e["y"]))))
            team["assigned"][e["id"]] = team["assigned"].get(e["id"], 0) + stats["attack"]
            return {"attack": e["id"]}, memory
        if close_melee:
            # one step back, away from the nearest threat, toward friends and the zone
            src = min(close_melee, key=lambda e: C.dist2(here, (e["x"], e["y"])))
            sp = (src["x"], src["y"])
            friends = [(u["x"], u["y"]) for u in obs["units"] if u["id"] != me["id"]]
            best, bscore = None, None
            for name, dx, dy in C.DIR_ITEMS:
                c = (here[0] + dx, here[1] + dy)
                if not C.passable(rows, w, h, c[0], c[1]) or c[1] * w + c[0] in own_blocked | enemy_blocked:
                    continue
                score = C.dist2(c, sp) * 4
                if friends:
                    score -= min(C.walk_dist(c, f) for f in friends) * 2
                if not C.in_zone(c, zone):
                    score -= 30
                if bscore is None or score > bscore:
                    best, bscore = name, score
            if best:
                return {"move": [best]}, memory
            if targets:
                e = min(targets, key=lambda e: (e["hp"], C.dist2(here, (e["x"], e["y"]))))
                team["assigned"][e["id"]] = team["assigned"].get(e["id"], 0) + stats["attack"]
                return {"attack": e["id"]}, memory
            return {}, memory

        # No enemy in reach: charge, repair, advance or rally.
        if me["energy"] <= 60:
            charger = C.claim_charger(obs, team, me["id"], here)
            if charger is not None:
                if C.walk_dist(here, charger) <= 1 and me["energy"] + obs["rules"]["charger"]["rate"] <= me["max_energy"]:
                    return {"charge": True}, memory
                mv = C.move_order(w, h, rows, obs, me, enemies, charger)
                if mv:
                    return mv, memory

        if av is not None and me["hp"] <= me["max_hp"] * 0.7 and not any(C.dist2(here, (e["x"], e["y"])) <= 49 for e in enemies):
            goal = (av["x"], av["y"])
            if C.walk_dist(here, goal) <= 1:
                return {}, memory
            mv = C.move_order(w, h, rows, obs, me, enemies, goal)
            if mv:
                return mv, memory

        goal = None
        if focus is not None and (team.get("engage") or C.dist2(here, (focus["x"], focus["y"])) <= 100):
            goal = (focus["x"], focus["y"])
        elif enemies:
            e = min(enemies, key=lambda e: C.dist2(here, (e["x"], e["y"])))
            goal = (e["x"], e["y"])
        if goal and C.dist2(here, goal) > 20:
            mv = C.move_order(w, h, rows, obs, me, enemies, goal)
            if mv:
                return mv, memory
        else:
            target = anchor
            if C.walk_dist(here, target) > 2:
                mv = C.move_order(w, h, rows, obs, me, enemies, target)
                if mv:
                    return mv, memory
        return {}, memory
    except BaseException:
        import traceback; traceback.print_exc()
        return {}, memory if isinstance(memory, dict) else {}
