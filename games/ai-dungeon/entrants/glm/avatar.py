"""Avatar: keep alive first. Flees from nearby enemies, repairs stopped or hurt robots
beside it, rallies by a charger inside the zone. Runs first each turn, so it refreshes
the team's shared knowledge and picks the squad's focus target."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common as C


def flee_step(obs, team, me, enemies):
    """One step away from the nearest enemies, staying inside the zone if possible."""
    w, h, rows = obs["width"], obs["height"], team["rows"]
    here = (me["x"], me["y"])
    blocked = set(u["y"] * w + u["x"] for u in obs["units"] if u["id"] != me["id"])
    blocked |= set(e["y"] * w + e["x"] for e in enemies)
    field = C.bfs_all(w, h, rows, blocked, [(e["x"], e["y"]) for e in enemies], radius=16)
    zone = obs["zone"]["next"] or obs["zone"]["current"]
    nxt = obs["zone"]["next"]
    anchor = team.get("anchor") or here
    here_i = here[1] * w + here[0]
    cur_d = field.get(here_i, 99)
    best, bscore = None, None
    for name, dx, dy in C.DIR_ITEMS:
        nx, ny = here[0] + dx, here[1] + dy
        if not C.passable(rows, w, h, nx, ny):
            continue
        ni = ny * w + nx
        if ni in blocked:
            continue
        d = field.get(ni, 99)
        score = d * 10
        if not C.in_zone((nx, ny), zone):
            score -= 25
        if nxt and C.in_zone((nx, ny), nxt):
            score += 3
        score -= (16 - min(16, C.walk_dist((nx, ny), anchor))) * 0.1
        guard = min((C.walk_dist((nx, ny), (u["x"], u["y"])) for u in obs["units"]
                     if u["kind"] == "melee" and u.get("energy")), default=0)
        score += max(0, 6 - guard) * 1.2
        if bscore is None or score > bscore:
            best, bscore = name, score
    if best is not None and bscore > cur_d * 10 - 25:
        return {"move": [best]}
    return {}


def step(obs, memory, team):
    try:
        memory = memory or {}
        C.init_team(team, obs)
        C.update(obs, team)
        me = C.me_of(obs)
        if me is None:
            return {}, memory
        turn = obs["turn"]
        team["assigned"] = {}
        team["claims"] = {}
        team["anchor"] = C.zone_anchor(obs, team)
        focus = C.pick_focus(obs, team)
        enemies = C.fresh_enemies(team, turn, 1)
        here = (me["x"], me["y"])
        robots = [u for u in obs["units"] if u["kind"] != "avatar"]
        kinds = obs["rules"]["kinds"]

        adjacent = [e for e in enemies if C.dist2((e["x"], e["y"]), here) <= 2]
        if adjacent and not any(e["kind"] == "melee" and C.dist2((e["x"], e["y"]), here) <= 9
                                for e in enemies):
            target = min(adjacent, key=lambda e: (e["hp"], e["id"]))
            return {"attack": target["id"]}, memory
        danger = []
        for e in enemies:
            d2 = C.dist2((e["x"], e["y"]), here)
            if d2 <= 20:
                danger.append(e)
            elif d2 <= 49:
                guards = sum(1 for u in robots if u["kind"] == "melee" and u["energy"]
                             and C.dist2((u["x"], u["y"]), (e["x"], e["y"])) <= 9)
                if guards < 2:
                    danger.append(e)
        if danger:
            memory["flee"] = turn
            return flee_step(obs, team, me, danger), memory

        patients = [r for r in robots
                    if C.walk_dist((r["x"], r["y"]), here) == 1
                    and (r["energy"] == 0 or r["hp"] < r["max_hp"] - 2)]
        if patients:
            patient = min(patients, key=lambda r: (r["energy"] != 0, r["hp"] / max(1, r["max_hp"]), r["id"]))
            return {"repair": patient["id"]}, memory

        anchor = team["anchor"]
        if C.walk_dist(here, anchor) > 1:
            mv = C.move_order(obs["width"], obs["height"], team["rows"], obs, me,
                              C.fresh_enemies(team, turn, 3), anchor, 1)
            if mv:
                return mv, memory
        return {}, memory
    except BaseException:
        import traceback; traceback.print_exc()
        return {}, memory if isinstance(memory, dict) else {}
