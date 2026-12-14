"""The v0 Dungeon rules as a `Game` (docs/DESIGN.md "Game 接口", "v0 规则"); standard library only.

Each player has an avatar (v0.3: not bought, no energy, weak; its death puts the player out) and commands a squad of
robots. Every turn all players' orders resolve at once, in the phases of ai-rpg Dungeon's decision 0076 (one unit of
time there is one turn here). "Unit" below means a robot or an avatar.

Only units with energy at the turn's start act (v0.2; the avatar always acts); a robot at 0 energy is stopped: it
stays on the map, can be attacked, gives its team no sight (v0.3.2), and ignores its orders until its avatar's repair
gives it energy again.

Movement and skills (v0.4, user decision 2026-10-18; each switchable by a rules key, defaults on):

- Move and attack: a robot whose kind has `move_and_attack` true (v0.5: melee only; ranged must choose) may give an
  order with both a `move` and an `attack` ({"move": ..., "attack": id}): it walks in phase A and its attack is
  checked in phase B from where it ended up, like any attack. It pays its kind's `action_drain` once for the turn
  (moved or hit). Avatars and the other orders stay one action a turn.
- Dash (v0.7, user decision 2026-10-19; replaces the blink with a strike): a kind with a `blink` setting ({"range",
  "cooldown", "energy"}; null or absent: no dash) may order `{"blink": [x, y]}` (never paired with an attack; the
  dasher makes no other attack that turn). The target must be a floor cell within `range` (Euclidean) and in line of
  sight. Its path is the straight line from its cell to the target, the cells `sight.line_cells` gives (the ray of
  line of sight; the start left out, the target included); it passes through any unit. All dashes of the turn resolve
  first in the move phase, one by one in the per-player drawn order (purpose "blink"), before anyone walks. When its
  turn comes: the first enemy unit standing on a path cell (a dasher that landed earlier this turn counts) is struck,
  and nobody else (own units are passed, never struck); then it lands on the target, or, when the target is occupied,
  on the first free cell walking back along the path (the strike is still judged on the whole path, so the unit on the
  target can be the one struck). No free cell before the start: the dash fails and costs nothing (no strike). A dash
  that lands costs `energy`, lets the unit dash again from the `cooldown`th turn after (`blink_ready_in` counts the
  turns in between) and counts as moving (it interrupts a repair). The strike deals the kind's `attack` in phase C with the other hits (a hit pays `action_drain`; it interrupts a repair
  and counts for kill credit). Walkers treat the dasher as standing on its landing cell. Each player's observation
  lists, under `blinks` (absent when there are none), last turn's dashes that started or ended on a cell it now sees.
- Fractional speed: a kind's `speed` may be a fraction (e.g. 1.5). Each unit carries a remainder (an exact
  Fraction, 0 at the start); the steps it may take this turn are floor(remainder + speed), and after the turn the
  remainder becomes remainder + speed - those steps, whether it walked or not. So speed 1.5 allows 1, 2, 1, 2, ...
  steps. The observation gives every own unit its `steps` for the coming turn; a longer move is cut to it.
- Pulse (v0.7, user decision 2026-10-19; replaces the mark): a kind with a `pulse` setting ({"energy", "cooldown",
  "radius", "damage", "stun_turns", "stun_immunity"}; the scout) may order `{"pulse": true}`, its whole action for the
  turn. It resolves after the moves and before the attacks, from where the unit stands: every enemy unit (avatars
  included) within `radius` (Euclidean, as attack ranges) and in its line of sight is hit for `damage` in phase C (a
  hit: it interrupts a repair and counts for kill credit) and stunned: all its orders of the next `stun_turns` turns
  are void (v0.8: 2; a pulse whose stun would start while the unit is still stunned does not lengthen it, recorded as
  already; one landing on its last void turn would stun turns that fall in its immunity, recorded as immune). A unit
  whose stun has ended is immune to stuns for `stun_immunity` turns (it still takes the damage); a pulse that would
  stun it then is recorded as blocked. A pulse costs `energy` and the next may come `cooldown` turns after; one that
  fails (no setting, cooldown, too little energy) costs nothing. Each own unit's observation has `stunned` (for how
  many of the coming turns its orders are void, 0 for none) and `stun_immune_until` (the last turn whose orders no
  pulse can void, or null: a pulse resolved on that turn may stun it for the turns after); a player sees last turn's
  pulses (`pulses`: the scout, its cell, the units hit that it can see) only when it sees the scout's cell, and
  `stunned` (the same count) on the enemies it sees.

- A, moves: every acting robot that was ordered to move takes its steps one sub-step at a time (a
  speed-2 robot has two). Several robots wanting the same cell: the first in the turn's drawn order gets it, the
  others stop for the rest of the turn. A robot may enter a cell its occupant leaves in the same sub-step only if the
  occupant really leaves; swaps and cycles do not move.
- B, attacks: checked against the positions after the moves and before any damage: the target must be an enemy unit
  alive at the turn's start, within the attacker's range (Euclidean) and in its line of sight. Then charges (ai-rpg's
  phase B): the robots ordered to charge, in the turn's drawn order, each take the first charger (by id) on or beside
  them (four-way) that no robot took this turn and gain `charger.rate` energy up to their kind's `max_energy`.
  Chargers are part of the map: nothing can damage them and they do not block anyone.
- C, damage: hits land one by one in the turn's drawn order, each taking at most the hp left. Units at 0 leave the map
  after all hits; a player whose avatar is gone is out at once, its robots removed (no kill credit for them). The
  kill goes to the player that dealt the unit the most damage over the whole match (v0.3.2, user decisions
  2026-10-18): damage is the hp each hit really removed (so the turn's drawn order can shift a lethal turn's share),
  repairs do not wipe it, and it is weighed once all of the turn's hits have landed. Players tied on that are ordered
  by a draw of the turn; the kill event records every player's damage and whether the damage or the draw decided.
  Zone damage counts for no one.
- Repair (v0.3, v0.3.2): an avatar ordered `{"repair": robot id}` beside (four-way) its own robot makes progress
  when the robot did not move this turn and neither of them was hit; any other order of the avatar, a move of the
  robot or a hit on either (an attack; zone damage does not interrupt) starts the count again. After
  `avatar.repair_turns` such turns in a row the robot regains ceil(`avatar.repair_hp_fraction` x its kind's hp) hp and
  `avatar.repair_energy` energy (each up to its max; nothing before the repair completes): this is also how a stopped
  robot, even at full hp, is restarted. No other healing exists; a destroyed unit is gone for good.
- Energy: a robot that really moved (at least one step) or whose attack hit pays its kind's `action_drain`; then every
  robot that had energy at the turn's start pays `drain` (also one that waited, failed or was stunned); energy never
  goes below 0, and a robot that reaches 0 stops.
- Then the zone moves on (zone.py; from v0.10 each phase's next zone is drawn with at least `zone.min_chargers`
  usable chargers where possible, and with the setting on every draw is a `zone_next` event in the replay) and
  units outside it lose the phase's damage (no kill credit); an avatar lost to it
  puts its player out. In sudden death (zone.py, v0.4) every unit, inside or not, loses the sudden-death damage.

Each player's squad is its own loadout (v0.1): `{"avatar": program, "robots": [{"kind", "program"}, ...]}`, the
robots bought within `budget` at the kinds' prices, at most `max_robots`; a squad that breaks these (or that the runner
found unreadable) puts its player out at turn 0. Upgrades (v0.6, user decision 2026-10-19): a robot may carry
`"upgrades": {"hp": shares, "energy": shares}`; each share costs `upgrades.price` out of the same budget and adds
`upgrades.hp.per_share` max hp or `upgrades.energy.per_share` max energy, at most `max_shares` of each per robot; the
avatar has none. The robot starts at its upgraded maxima, which are also the caps for repair and charging (repair
heals ceil(fraction x upgraded max hp)); nothing else changes, and kill points and kill shares use the base price. A unit whose program failed this turn (the answer's "errors") waits,
and the failure is recorded.

The match ends when at most one player is left or after `max_turns`. Score (v0.6, user decisions 2026-10-18/19):
first a strict ranking (`Game.ranking`): players still in at the end rank above everyone out, later out above earlier
out, players out on the same turn forming one tier; inside a tier more kill points, then more damage dealt to enemy
units (hp really removed by attacks over the match), then a recorded draw; a sole survivor is always first. Rank
points are `score.rank_points` per player placed below (10 x (n - r)). Kill points go to the player credited with the
kill: a robot is worth its price / `score.points_price` (rounded, at least 1), an avatar `score.avatar_points` plus
the points of its player's robots still on the map; zone, sudden-death and fault removals give none. The score is
rank points plus kill points, all integers. The old kill share by price (an avatar worth what is left of its player's
1) is kept as the diagnostic `kill_share`. A player that fails
the protocol `max_strikes` times in a row is out at once, units removed, no kill credit.

Random draws come only from `random.Random(f"dungeon-lab:{seed}:{turn}:{purpose}")`, so a seed and the same orders
give the same match. The units' order in a phase (moves, blinks, charges, hits) is drawn per player (v0.7): each
player's units get keys from that player's own stream (`...:{purpose}:seat{owner}`), and all go by key, so units a
player cannot see never change the order of its own units (`Game._unit_order`).
"""
from __future__ import annotations

from copy import deepcopy
from fractions import Fraction
import hashlib
import json
import math
from pathlib import Path
import random

from . import mapgen, zone
from .sight import line_cells, sees, within

RULES_PATH = Path(__file__).with_name("rules.json")
DIRECTIONS = {"N": (0, -1), "E": (1, 0), "S": (0, 1), "W": (-1, 0)}
# The energy ledger's columns (a turn record's `energy`: unit id -> one row per robot alive at the turn's start).
ENERGY_FIELDS = ("before", "skill_cost", "action_drain", "idle_drain", "charge_gain", "repair_gain", "after")
# What `Game.state` covers (and so the replay's per-turn state hash).
STATE_COVERAGE = ("turn", "done", "units (id, owner, kind, x, y, hp, energy)", "pace (speed remainders)",
                  "blink_ready", "pulse_ready", "stunned", "stun_immune", "last_blinks", "last_pulses",
                  "repairs (progress)", "dealt (cumulative damage by player)", "kills", "credited", "squad_value",
                  "kill_points", "damage_dealt (hp removed from enemy units by attacks, per player)",
                  "zone (all internals)", "out_turn", "out_reason", "invalid", "program_errors")


class StaleAnswer(ValueError):
    """An answer to an earlier turn's observation (it came in late): the runner skips it, it is not a strike."""


def load_rules(path: Path = RULES_PATH) -> dict:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def squad_problem(squad, rules: dict) -> str | None:
    """Why `squad` ({"avatar": program, "robots": [{"kind", "program"}, ...]}) is not a valid loadout under `rules`,
    or None when it is. Total: any value at all gives a reason or None, never an exception."""
    if isinstance(squad, dict) and (isinstance(squad.get("avatar"), dict) or "upgrades" in squad):
        return "the avatar cannot be upgraded (upgrades go on a robot: robots[i].upgrades)"
    if not isinstance(squad, dict) or not isinstance(squad.get("avatar"), str) or not squad["avatar"]:
        return "the squad needs an avatar program"
    robots = squad.get("robots")
    if not isinstance(robots, list) or not robots:
        return "the squad needs a list of at least one robot"
    if len(robots) > rules["max_robots"]:
        return f"{len(robots)} robots, more than max_robots {rules['max_robots']}"
    cost = 0
    for slot, robot in enumerate(robots):
        kind = robot.get("kind") if isinstance(robot, dict) else None
        if not isinstance(kind, str) or kind not in rules["kinds"]:
            return f"robot {slot}: kind must be one of {sorted(rules['kinds'])}"
        if not isinstance(robot.get("program"), str) or not robot["program"]:
            return f"robot {slot}: no program"
        problem = _upgrade_problem(robot.get("upgrades", {}), rules)
        if problem:
            return f"robot {slot}: {problem}"
        cost += rules["kinds"][robot["kind"]]["price"]
    spent = sum(upgrade_cost(robot.get("upgrades"), rules) for robot in robots)
    if cost + spent > rules["budget"]:
        return (f"the squad costs {cost + spent} (robots {cost}, upgrades {spent}), over the budget of "
                f"{rules['budget']}")
    return None


def _upgrade_problem(upgrades, rules: dict) -> str | None:
    if not isinstance(upgrades, dict):
        return 'upgrades must be {"hp": shares, "energy": shares}'
    unknown = sorted(str(k) for k in upgrades if k not in ("hp", "energy"))
    if unknown:
        return f"unknown upgrade {unknown[0]!r:.40} (upgrades are hp and energy)"
    for key, shares in upgrades.items():
        if not isinstance(shares, int) or isinstance(shares, bool) or shares < 0:
            return f"{key} upgrade shares must be a whole number from 0, not {shares!r:.40}"
        cap = rules["upgrades"][key]["max_shares"]
        if shares > cap:
            return f"{shares} {key} upgrade shares, more than {cap}"
    return None


def upgrade_cost(upgrades, rules: dict) -> int:
    """Gold for one robot's upgrade shares (a valid `upgrades` dict, or None)."""
    return rules["upgrades"]["price"] * sum((upgrades or {}).values()) if "upgrades" in rules else 0


def turn_limit(rules: dict, turn: int, robots: int) -> float:
    """A player's limit for answering the observation of `turn` when it has `robots` robots on the map (stopped ones
    too; the avatar does not count): `time_limits[0]` for turn 0, else `time_limits[1] + time_per_extra_robot x
    max(0, robots - 1)` (user decisions 2026-10-18, v0.4)."""
    first, later = rules["time_limits"]
    if turn == 0:
        return float(first)
    return round(float(later) + float(rules.get("time_per_extra_robot") or 0) * max(0, robots - 1), 6)


def robot_points(rules: dict, kind: str) -> int:
    """Kill points for destroying a robot of `kind` (v0.6): its price / `score.points_price`, rounded half up, at
    least 1 (at the v0.5 prices: melee and ranged 3, scout 1)."""
    return max(1, math.floor(rules["kinds"][kind]["price"] / rules["score"]["points_price"] + 0.5))


def combinations(rules: dict, kind: str) -> set[frozenset]:
    """The pairs of order keys a unit of `kind` may give in one turn: move and attack when its kind's
    `move_and_attack` is true (v0.5). A dash (`blink`, v0.7) is never paired: its strike is the path's."""
    pairs = set()
    stats = rules["kinds"].get(kind, {}) if kind != "avatar" else {}
    if stats.get("move_and_attack"):
        pairs.add(frozenset(("move", "attack")))
    return pairs


class Game:
    """One match of the players whose loadouts are `squads` on the map of `seed` (interface in docs/DESIGN.md).
    `squads[i]` is player i's `{"avatar": program, "robots": [{"kind", "program"}, ...]}`, or a string saying why its
    submission could not be read; either kind of invalid submission puts the player out at turn 0."""

    def __init__(self, squads: list, seed: int, rules: dict | None = None) -> None:
        self.rules = deepcopy(rules) if rules is not None else load_rules()
        n = len(squads)
        if not self.rules["min_players"] <= n <= self.rules["max_players"]:
            raise ValueError(f"{n} players: this ruleset takes {self.rules['min_players']}-{self.rules['max_players']}")
        self.n, self.seed, self.turn = n, int(seed), 0
        dungeon = mapgen.generate(self.seed, n, self.rules["map"])
        self.rows: list[str] = dungeon["rows"]
        self.spawns = dungeon["spawns"]
        self.chargers = [{"id": f"c{i + 1}", "x": x, "y": y} for i, (x, y) in enumerate(dungeon["chargers"])]
        charger_cells = {(c["x"], c["y"]) for c in self.chargers}
        self.out_turn: list[int | None] = [None] * n          # the turn a player went out (None: still in)
        self.out_reason: list[str | None] = [None] * n
        self.invalid: list[str | None] = [None] * n           # why a player's submission was refused
        self.squad_value = [0] * n                            # total price of each player's robots
        self.gold: list[dict | None] = [None] * n            # v0.6: gold on robots, on upgrades, unspent
        self.units: dict[str, dict] = {}
        self.roster: dict[str, dict] = {}                     # unit id -> owner, slot, kind, program (static)
        for player, (squad, spawn) in enumerate(zip(squads, self.spawns)):
            problem = squad if isinstance(squad, str) else squad_problem(squad, self.rules)
            if problem is not None:
                self.invalid[player], self.out_turn[player], self.out_reason[player] = problem, 0, "invalid"
                continue
            self.squad_value[player] = sum(self.rules["kinds"][r["kind"]]["price"] for r in squad["robots"])
            on_upgrades = sum(upgrade_cost(r.get("upgrades"), self.rules) for r in squad["robots"])
            self.gold[player] = {"budget": self.rules["budget"], "robots": self.squad_value[player],
                                 "upgrades": on_upgrades,
                                 "unspent": self.rules["budget"] - self.squad_value[player] - on_upgrades}
            cells = sorted(((cell, d) for cell, d in mapgen.walk_distances(self.rows, spawn).items()
                            if cell not in charger_cells), key=lambda item: (item[1], item[0][1], item[0][0]))
            avatar = f"{player}-avatar"
            self.roster[avatar] = {"owner": player, "slot": None, "kind": "avatar", "program": squad["avatar"],
                                   "max_hp": self.rules["avatar"]["hp"], "max_energy": None}
            self.units[avatar] = {"id": avatar, "owner": player, "kind": "avatar", "x": cells[0][0][0],
                                  "y": cells[0][0][1], "hp": self.rules["avatar"]["hp"], "energy": None}
            counts: dict[str, int] = {}
            for slot, ((cell, _), robot) in enumerate(zip(cells[1:], squad["robots"])):
                kind = robot["kind"]
                counts[kind] = counts.get(kind, 0) + 1
                unit_id = f"{player}-{kind}{counts[kind]}"
                stats = self.rules["kinds"][kind]
                shares = {key: (robot.get("upgrades") or {}).get(key, 0) for key in ("hp", "energy")}
                extra = {key: shares[key] * self.rules["upgrades"][key]["per_share"] if shares[key] else 0
                         for key in shares}
                self.roster[unit_id] = {"owner": player, "slot": slot, "kind": kind, "program": robot["program"],
                                        "upgrades": shares, "max_hp": stats["hp"] + extra["hp"],
                                        "max_energy": stats["max_energy"] + extra["energy"]}
                self.units[unit_id] = {"id": unit_id, "owner": player, "kind": kind, "x": cell[0], "y": cell[1],
                                       "hp": self.roster[unit_id]["max_hp"],
                                       "energy": self.roster[unit_id]["max_energy"]}
        self.zone = zone.initial_zone(self.rows, self.rules["zone"], self.seed)
        self.kills = [Fraction(0)] * n                        # kill share by price (a diagnostic since v0.6)
        self.credited = [Fraction(0)] * n                     # kill shares already given for each player's units
        self.kill_points = [0] * n                            # v0.6: integer kill points (see robot_points)
        self.damage_dealt = [0] * n                           # v0.6: hp really removed from enemy units by attacks
        self.dealt: dict[str, dict[int, int]] = {}            # unit id -> {player: damage dealt to it this match}
        self.repairs: dict[str, dict] = {}                    # avatar id -> {"robot", "turns"}: a repair under way
        self.pace: dict[str, Fraction] = {}                   # unit id -> remainder of a fractional speed
        self.blink_ready: dict[str, int] = {}                 # unit id -> first turn it may blink again
        self.last_blinks: list[dict] = []                     # last turn's blinks (for the observations)
        self.pulse_ready: dict[str, int] = {}                 # unit id -> first turn it may pulse again
        self.stunned: dict[str, int] = {}                     # unit id -> the last turn its orders are void
        self.stun_immune: dict[str, int] = {}                 # unit id -> the last turn no pulse can stun it
        self.last_pulses: list[dict] = []                     # last turn's pulses (for the observations)
        self.program_errors: dict[str, int] = {}
        self.record: dict = {}                                # the last turn's facts and reasons (`step`)
        self._swept: set[str] = set()
        self.done = sum(t is None for t in self.out_turn) <= 1

    # ---- what a player sees ----

    def _steps(self, uid: str) -> int:
        """The steps unit `uid` may take this turn (experiment hook: fractional speed)."""
        speed = Fraction(str(self._stats(self.units[uid]["kind"])["speed"]))
        return math.floor(self.pace.get(uid, Fraction(0)) + speed)

    def limit(self, player: int) -> float:
        """Seconds player `player` has to answer this turn's observation (`turn_limit`)."""
        robots = sum(1 for u in self._alive(player) if u["kind"] != "avatar")
        return turn_limit(self.rules, self.turn, robots)

    def _max(self, uid: str, key: str):
        """Unit `uid`'s effective maximum ("hp" or "energy"): its kind's, plus its upgrades (v0.6); None for an
        avatar's energy."""
        known = self.roster.get(uid, {}).get(f"max_{key}")
        if known is not None:
            return known
        kind = self.units[uid]["kind"]
        if kind == "avatar":
            return self.rules["avatar"]["hp"] if key == "hp" else None
        return self.rules["kinds"][kind]["hp" if key == "hp" else "max_energy"]

    def _stats(self, kind: str) -> dict:
        return self.rules["avatar"] if kind == "avatar" else self.rules["kinds"][kind]

    def _alive(self, player: int) -> list[dict]:
        return [u for u in self.units.values() if u["owner"] == player]

    def _sight(self, unit: dict) -> set[tuple[int, int]]:
        """The cells `unit` sees from where it stands: its vision radius (Euclidean) and line of sight."""
        cells = set()
        radius = self._stats(unit["kind"])["vision"]
        r = int(radius)
        for y in range(max(0, unit["y"] - r), min(len(self.rows), unit["y"] + r + 1)):
            for x in range(max(0, unit["x"] - r), min(len(self.rows[0]), unit["x"] + r + 1)):
                if sees(self.rows, (unit["x"], unit["y"]), (x, y), radius):
                    cells.add((x, y))
        return cells

    def _sources(self, player: int) -> dict[str, set]:
        """What each of the player's sources of sight sees: unit id -> its sight."""
        sources = {}
        for unit in self._alive(player):
            if unit["energy"] == 0:
                continue                                  # a stopped robot sees nothing
            sources[unit["id"]] = self._sight(unit)
        return sources

    def _visible_cells(self, player: int) -> set[tuple[int, int]]:
        return set().union(*self._sources(player).values())

    def observation(self, player: int) -> dict:
        """Player `player`'s view this turn: only what its units see (no global state). Chargers show as `C` in
        the view where seen. The avatar is one of `units` (kind "avatar", energy None, its repair under way)."""
        return self.observe(player)[0]

    def observe(self, player: int) -> tuple[dict, dict]:
        """(`observation(player)`, where it came from): the record of which enemy units the player sees and by
        which sources (`seen`: enemy id -> sorted source names). The second
        part is for the replay only; it never goes to a player."""
        sources = self._sources(player)
        cells = set().union(*sources.values())
        chargers = {(c["x"], c["y"]) for c in self.chargers}
        view = ["".join(("C" if (x, y) in chargers else self.rows[y][x]) if (x, y) in cells else " "
                        for x in range(len(self.rows[0])))
                for y in range(len(self.rows))]
        own = [{"id": u["id"], "kind": u["kind"], "x": u["x"], "y": u["y"], "hp": u["hp"], "energy": u["energy"],
                "max_hp": self._max(u["id"], "hp"), "max_energy": self._max(u["id"], "energy"),
                "slot": self.roster[u["id"]]["slot"], "program": self.roster[u["id"]]["program"],
                "steps": self._steps(u["id"])}
               | ({"repair": deepcopy(self.repairs.get(u["id"]))} if u["kind"] == "avatar" else {})
               | ({"blink_ready_in": max(0, self.blink_ready.get(u["id"], 0) - (self.turn + 1))}
                  if self._stats(u["kind"]).get("blink") else {})
               | ({"pulse_ready_in": max(0, self.pulse_ready.get(u["id"], 0) - (self.turn + 1))}
                  if self._stats(u["kind"]).get("pulse") else {})
               | {"stunned": self._stunned_for(u["id"]),
                  "stun_immune_until": self.stun_immune.get(u["id"])}
               for u in self._alive(player)]
        enemies = [{"id": u["id"], "owner": u["owner"], "kind": u["kind"], "x": u["x"], "y": u["y"], "hp": u["hp"],
                    "stopped": u["energy"] == 0, "stunned": self._stunned_for(u["id"])}
                   for u in self.units.values() if u["owner"] != player and (u["x"], u["y"]) in cells]
        rules = {key: self.rules[key] for key in ("max_turns", "budget", "max_robots", "kinds", "upgrades", "charger",
                                                  "avatar", "zone", "score", "time_limits", "program_time_share")}
        rules["time_per_extra_robot"] = self.rules.get("time_per_extra_robot") or 0
        observation = {"turn": self.turn, "you": player, "players": self.n, "turn_limit": self.limit(player),
                "in": [t is None for t in self.out_turn],
                "width": len(self.rows[0]), "height": len(self.rows), "view": view,
                "units": own, "enemies": enemies,
                "zone": zone.view(self.zone, self.rules["zone"], self.turn),
                "rules": rules}
        if self.last_blinks:
            seen = [dict(b) for b in self.last_blinks if b["owner"] == player
                    or tuple(b["from"]) in cells or tuple(b["to"]) in cells]
            if seen:                                      # an empty list would tell that someone blinked somewhere
                observation["blinks"] = seen
        pulses = [{"unit": q["unit"], "owner": q["owner"], "at": list(q["at"]),
                   "hit": [h for h in q["hit"] if h in self.units and (self.units[h]["owner"] == player
                           or (self.units[h]["x"], self.units[h]["y"]) in cells)]}
                  for q in self.last_pulses if q["owner"] == player or tuple(q["at"]) in cells]
        if pulses:                                        # only pulses whose scout's cell it sees
            observation["pulses"] = pulses
        return observation, self._provenance(sources, enemies)

    def _stunned_for(self, uid: str) -> int:
        """How many of the coming turns unit `uid`'s orders are void (0: none)."""
        return max(0, self.stunned.get(uid, self.turn) - self.turn)

    @staticmethod
    def _provenance(sources: dict[str, set], enemies: list[dict]) -> dict:
        seen = {e["id"]: sorted(name for name, cells in sources.items() if (e["x"], e["y"]) in cells)
                for e in enemies}
        return {"seen": seen}

    @staticmethod
    def dumps(observation: dict) -> str:
        """The observation as the line sent to its player (the bytes the replay's observation hash is taken of)."""
        return json.dumps(observation, separators=(",", ":")) + "\n"

    def encode(self, player: int) -> str:
        return self.dumps(self.observation(player))

    # ---- what a player answers ----

    def decode(self, player: int, line: str, notes: dict | None = None) -> dict:
        """One line of JSON `{"turn": t, "orders": {robot id: order}, "errors": {robot id: text}}` →
        {robot id: order}, where `t` echoes the observation's `turn`. An order is `{"move": "N"}` (or a list of
        directions up to the unit's steps), `{"attack": enemy unit id}`, `{"charge": true}`, `{"repair": robot id}`,
        `{"blink": [x, y]}`, `{"pulse": true}` or `{}` (wait); `move` may be paired with
        `attack` where `combinations` allows it. "errors"
        (optional, written by the loader) names robots whose program failed this turn: they wait, decoded as
        `{"error": text}`. An answer to an earlier turn raises StaleAnswer; a malformed answer (a missing or wrong
        `turn` included) raises ValueError (a protocol failure); an order that cannot be carried out is not an error,
        it just fails. `notes` (a dict, for the replay), when given, gets `ignored`: ids in the answer that are not
        the player's live units, and `capped`: {unit id: steps asked} for moves cut to the unit's steps."""
        try:
            answer = json.loads(line)
        except ValueError as error:
            raise ValueError("not JSON") from error
        if not isinstance(answer, dict) or not isinstance(answer.get("orders", {}), dict):
            raise ValueError("expected {\"turn\": t, \"orders\": {...}}")
        turn = answer.get("turn")
        if not isinstance(turn, int) or isinstance(turn, bool):
            raise ValueError("expected an integer \"turn\" echoing the observation's")
        if turn < self.turn:
            raise StaleAnswer(f"answer to turn {turn}")
        if turn != self.turn:
            raise ValueError(f"turn {turn} is not the current turn {self.turn}")
        orders = {}
        for unit_id, order in answer.get("orders", {}).items():
            unit = self.units.get(unit_id)
            if unit is None or unit["owner"] != player:
                if notes is not None:
                    notes.setdefault("ignored", []).append(str(unit_id)[:64])
                continue                                  # not one of this player's robots alive: ignored
            if not isinstance(order, dict) or (len(order) > 1
                                                and frozenset(order) not in combinations(self.rules, unit["kind"])):
                raise ValueError(f"order for {unit_id} must be one action (or an allowed pair), got keys "
                                 f"{sorted(order)[:4]}")
            decoded = {}
            if "move" in order:
                steps = order["move"] if isinstance(order["move"], list) else [order["move"]]
                if not steps or any(step not in DIRECTIONS for step in steps):
                    raise ValueError(f"move for {unit_id} must be N, E, S, W or a list of them")
                decoded["move"] = steps[:self._steps(unit_id)]
                if notes is not None and len(steps) > len(decoded["move"]):
                    notes.setdefault("capped", {})[unit_id] = len(steps)
            if "attack" in order:
                if not isinstance(order["attack"], str):
                    raise ValueError(f"attack for {unit_id} must be a robot id")
                decoded["attack"] = order["attack"]
            if "blink" in order:
                spot = order["blink"]
                if not (isinstance(spot, list) and len(spot) == 2 and all(type(v) is int for v in spot)):
                    raise ValueError(f"blink for {unit_id} must be [x, y]")
                decoded["blink"] = list(spot)
            if decoded:
                orders[unit_id] = decoded
            elif "charge" in order:
                if order["charge"] is not True:
                    raise ValueError(f"charge for {unit_id} must be true")
                orders[unit_id] = {"charge": True}
            elif "repair" in order:
                if not isinstance(order["repair"], str):
                    raise ValueError(f"repair for {unit_id} must be a robot id")
                orders[unit_id] = {"repair": order["repair"]}
            elif "pulse" in order:
                if order["pulse"] is not True:
                    raise ValueError(f"pulse for {unit_id} must be true")
                orders[unit_id] = {"pulse": True}
            elif order:
                raise ValueError(f"unknown order for {unit_id}")
        errors = answer.get("errors", {})
        if not isinstance(errors, dict) or not all(isinstance(text, str) for text in errors.values()):
            raise ValueError("\"errors\" must map robot ids to text")
        for unit_id, text in errors.items():
            unit = self.units.get(unit_id)
            if unit is not None and unit["owner"] == player:
                orders[unit_id] = {"error": text[:300]}
        return orders

    # ---- resolving a turn ----

    def _order(self, purpose: str, ids) -> list:
        """A draw among players (kill credit ties, rank ties): one stream for the purpose."""
        ids = sorted(ids)
        random.Random(f"dungeon-lab:{self.seed}:{self.turn}:{purpose}").shuffle(ids)
        return ids

    def _unit_order(self, purpose: str, ids) -> list:
        """The turn's drawn order of units (v0.7, closes DESIGN pending 20): each player draws a key for each of its
        own units in `ids` (by id) from its own stream, `dungeon-lab:{seed}:{turn}:{purpose}:seat{owner}`, and the
        units go by key (then id). So the order of a player's own units depends only on which of its own units take
        part, never on units it cannot see."""
        own: dict[int, list[str]] = {}
        for uid in sorted(ids):
            own.setdefault(self.units[uid]["owner"], []).append(uid)
        keys = {}
        for owner, uids in own.items():
            stream = random.Random(f"dungeon-lab:{self.seed}:{self.turn}:{purpose}:seat{owner}")
            for uid in uids:
                keys[uid] = stream.random()
        return sorted(keys, key=lambda uid: (keys[uid], uid))

    def _result(self, uid: str, entry: dict) -> None:
        """Record the result of one of unit `uid`'s actions this turn (the turn record's `units`)."""
        self.record["units"][uid]["res"].append(entry)

    def _ledger(self, uid: str, field: int, amount: int) -> None:
        """Add `amount` to column `field` of unit `uid`'s energy ledger this turn (ENERGY_FIELDS)."""
        row = self.record["energy"].get(uid)
        if row is not None:
            row[field] += amount

    def _moves(self, orders: dict[str, dict], events: list) -> set[str]:
        """Phase A; returns the robots that moved at least one step. Records each mover's steps and why it stopped."""
        moving = {uid: o["move"] for uid, o in orders.items() if "move" in o}
        moved: set[str] = set()
        stopped: set[str] = set()
        done_steps = {uid: 0 for uid in moving}
        why: dict[str, dict] = {}                             # unit id -> at which step and why it stopped
        for sub in range(max((len(s) for s in moving.values()), default=0)):
            want = {}
            claimed: dict[tuple, str] = {}
            stepping = [u for u, s in moving.items() if len(s) > sub and u not in stopped]
            for uid in self._unit_order(f"moves:{sub}", stepping):
                unit = self.units[uid]
                dx, dy = DIRECTIONS[moving[uid][sub]]
                target = (unit["x"] + dx, unit["y"] + dy)
                if self.rows[target[1]][target[0]] != ".":
                    stopped.add(uid)                          # a wall
                    why[uid] = {"reason": "wall", "sub": sub}
                    continue
                if target in claimed:
                    stopped.add(uid)                          # someone earlier in the order claimed it
                    why[uid] = {"reason": "contested", "sub": sub, "by": claimed[target]}
                    continue
                want[uid] = target
                claimed[target] = uid
            occupant = {(u["x"], u["y"]): uid for uid, u in self.units.items()}
            done: set[str] = set()
            changed = True
            while changed:
                changed = False
                for uid, target in want.items():
                    if uid in done:
                        continue
                    other = occupant.get(target)
                    if other is None or other in done:
                        done.add(uid)
                        changed = True
            for uid, target in want.items():
                if uid in done:
                    unit = self.units[uid]
                    events.append({"type": "move", "unit": uid, "from": [unit["x"], unit["y"]], "to": list(target)})
                    done_steps[uid] += 1
                else:
                    stopped.add(uid)                          # blocked by a robot that did not leave (swaps, cycles)
                    other = occupant[target]
                    why[uid] = {"reason": self._blocked(uid, other, want, done, occupant), "sub": sub, "by": other}
            for uid in done:
                self.units[uid]["x"], self.units[uid]["y"] = want[uid]
            moved |= done
        for uid in sorted(moving):
            status = ("ok" if done_steps[uid] == len(moving[uid]) else "partial" if done_steps[uid] else "failed")
            self._result(uid, {"a": "move", "req": len(moving[uid]), "done": done_steps[uid], "status": status}
                         | why.get(uid, {}))
        return moved

    @staticmethod
    def _blocked(uid: str, other: str, want: dict, done: set, occupant: dict) -> str:
        """Why `uid` could not enter the cell `other` stands on: `occupied` (other did not try to move this step),
        `swap` or `cycle` (other's way leads back to uid), `not_vacated` (other tried to move but was stopped)."""
        if other not in want:
            return "occupied"
        chain, cur, seen = 1, other, {uid}
        while cur in want and cur not in done and cur not in seen:
            seen.add(cur)
            nxt = occupant.get(want[cur])
            if nxt == uid:
                return "swap" if chain == 1 else "cycle"
            chain, cur = chain + 1, nxt
        return "not_vacated"

    def _blinks(self, orders: dict[str, dict], events: list) -> tuple[set[str], list[tuple]]:
        """The turn's dashes, before anyone walks (module docstring): (the units that landed, their strikes as hits
        (dasher, struck unit, damage) for phase C)."""
        landed: set[str] = set()
        strikes: list[tuple] = []
        self.last_blinks = []
        for uid in self._unit_order("blink", [u for u, o in orders.items() if "blink" in o]):
            unit = self.units[uid]
            cfg = self._stats(unit["kind"]).get("blink")
            x, y = orders[uid]["blink"]
            start = (unit["x"], unit["y"])
            event = {"type": "blink", "unit": uid, "from": list(start), "to": [x, y]}
            occupant = {(u["x"], u["y"]): u["id"] for u in self.units.values()}
            detail = {"unit": uid, "from": event["from"], "to": [x, y], "energy": [unit["energy"]],
                      "ready_turn": [self.blink_ready.get(uid, 0)]}
            reason, struck, spot = None, None, None
            if not cfg:
                result = "cannot_blink"
            elif self.turn < self.blink_ready.get(uid, 0):
                result = "cooldown"
            elif unit["energy"] is not None and unit["energy"] < cfg["energy"]:
                result = "no_energy"
            elif not (0 <= y < len(self.rows) and 0 <= x < len(self.rows[0])):
                result, reason = "out_of_reach", "off_map"
            elif self.rows[y][x] != ".":
                result, reason = "out_of_reach", "not_floor"
            elif not within(start, (x, y), cfg["range"]):
                result, reason = "out_of_reach", "out_of_range"
            elif not sees(self.rows, start, (x, y), cfg["range"]):
                result, reason = "out_of_reach", "line_of_sight"
            else:
                path = line_cells(start, (x, y))
                detail["path"] = [list(c) for c in path]
                spot = next((c for c in reversed(path) if c not in occupant), None)
                if spot is None:
                    result, reason = "blocked", "no_free_cell"
                    detail["by"] = occupant[(x, y)]
                else:
                    result = "blinked"
                    struck = next((occupant[c] for c in path if c in occupant
                                   and self.units[occupant[c]]["owner"] != unit["owner"]), None)
                    if (x, y) in occupant:
                        detail["fallback"] = {"landed": list(spot), "reason": "occupied", "by": occupant[(x, y)]}
                    unit["x"], unit["y"] = spot
                    if unit["energy"] is not None:
                        before = unit["energy"]
                        unit["energy"] = max(0, unit["energy"] - cfg["energy"])
                        self._ledger(uid, 1, before - unit["energy"])
                    self.blink_ready[uid] = self.turn + cfg["cooldown"]
                    landed.add(uid)
                    self.last_blinks.append({"unit": uid, "owner": unit["owner"], "from": event["from"],
                                             "to": list(spot)})
                    if struck is not None:
                        strikes.append((uid, struck, self._stats(unit["kind"])["attack"]))
            events.append(event | {"result": result} | ({"landed": list(spot)} if result == "blinked" else {})
                          | ({"struck": struck} if struck else {}))
            detail["energy"].append(unit["energy"])
            detail["ready_turn"].append(self.blink_ready.get(uid, 0))
            if result == "blinked":
                detail["landed"] = list(spot)
                detail["struck"] = struck
            self.record["blinks"].append(detail | {"result": result} | ({"reason": reason} if reason else {}))
            self._result(uid, {"a": "blink", "to": [x, y], "status": "ok" if result == "blinked" else "failed"}
                         | ({"landed": list(spot)} if result == "blinked" else {"reason": reason or result}))
            if struck is not None:
                self._result(uid, {"a": "attack", "target": struck, "via": "dash", "status": "hit"})
        return landed, strikes

    def _pulses(self, orders: dict[str, dict], events: list) -> list[tuple]:
        """The turn's pulses, after the moves and before the attacks (module docstring): their hits (scout, unit,
        damage) for phase C. Stuns land on the next turn."""
        hits: list[tuple] = []
        self.last_pulses = []
        for uid in sorted(u for u, o in orders.items() if "pulse" in o):
            unit = self.units[uid]
            cfg = self._stats(unit["kind"]).get("pulse")
            at = (unit["x"], unit["y"])
            if not cfg:
                result = "cannot_pulse"
            elif self.turn < self.pulse_ready.get(uid, 0):
                result = "cooldown"
            elif unit["energy"] is not None and unit["energy"] < cfg["energy"]:
                result = "no_energy"
            else:
                result = "pulsed"
            entry = {"a": "pulse", "status": "ok" if result == "pulsed" else "failed"}
            if result != "pulsed":
                events.append({"type": "pulse", "unit": uid, "at": list(at), "result": result})
                self._result(uid, entry | {"reason": result})
                continue
            before = unit["energy"]
            unit["energy"] = max(0, unit["energy"] - cfg["energy"])
            self._ledger(uid, 1, before - unit["energy"])
            ready = self.pulse_ready.get(uid, 0)
            self.pulse_ready[uid] = self.turn + cfg["cooldown"]
            hit = sorted(u["id"] for u in self.units.values() if u["owner"] != unit["owner"]
                         and sees(self.rows, at, (u["x"], u["y"]), cfg["radius"]))
            stunned, immune, already = [], [], []
            for target in hit:
                hits.append((uid, target, cfg["damage"]))
                if self.stunned.get(target, -1) >= self.turn + 1:
                    already.append(target)                # still stunned: the stun is not lengthened
                elif self.stun_immune.get(target, -1) >= self.turn + 1:
                    immune.append(target)
                else:
                    stunned.append(target)
                    self.stunned[target] = self.turn + cfg.get("stun_turns", 1)
                    self.stun_immune[target] = self.stunned[target] + cfg["stun_immunity"]
            self.last_pulses.append({"unit": uid, "owner": unit["owner"], "at": list(at), "hit": hit})
            events.append({"type": "pulse", "unit": uid, "at": list(at), "result": result, "hit": hit,
                           "stunned": stunned, "immune": immune, "already": already})
            self.record["pulses"].append({"unit": uid, "at": list(at), "hit": hit, "stunned": stunned,
                                          "already": already, "stun_turns": cfg.get("stun_turns", 1),
                                          "immune": immune, "energy": [before, unit["energy"]],
                                          "ready_turn": [ready, self.pulse_ready[uid]]})
            self._result(uid, entry | {"hit": len(hit), "stunned": len(stunned), "immune": len(immune),
                                       "already": len(already)})
        return hits

    def _attacks(self, orders: dict[str, dict], events: list, start: dict | None = None) -> list[tuple[str, str]]:
        """Phase B's attack checks. `start` ({unit id: (x, y)} at the turn's start) lets the record say whether
        either side moved before the check (attacks are checked from the positions after the moves)."""
        hits = []
        start = start or {}
        for uid, order in orders.items():
            if "attack" not in order:
                continue
            attacker, target = self.units[uid], self.units.get(order["attack"])
            stats = self._stats(attacker["kind"])
            entry = {"a": "attack", "target": order["attack"]}
            reason = None
            if target is None or target["owner"] == attacker["owner"]:
                result = "no_target"
                reason = ("own_unit" if target is not None else
                          "target_gone" if order["attack"] in self.roster else "unknown_target")
            elif stats["attack"] <= 0:
                result = reason = "cannot_attack"
            else:
                a, b = (attacker["x"], attacker["y"]), (target["x"], target["y"])
                entry["d2"] = (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2
                s, t = start.get(uid, a), start.get(target["id"], b)
                if s != a or t != b:
                    entry["moved"] = [s != a, t != b]          # [attacker, target] moved before the check
                    entry["d2_start"] = (s[0] - t[0]) ** 2 + (s[1] - t[1]) ** 2
                if not sees(self.rows, a, b, stats["range"]):
                    result = "out_of_reach"
                    reason = "out_of_range" if not within(a, b, stats["range"]) else "line_of_sight"
                else:
                    result = "hit"
                    hits.append((uid, target["id"]))
            events.append({"type": "attack", "unit": uid, "target": order["attack"], "result": result})
            self._result(uid, entry | ({"status": "hit"} if result == "hit" else {"status": "miss", "reason": reason}))
        return hits

    def _charges(self, orders: dict[str, dict], events: list) -> None:
        taken: set[str] = set()
        for uid in self._unit_order("charge", [u for u, o in orders.items() if "charge" in o]):
            unit = self.units[uid]
            if unit["energy"] is None:
                events.append({"type": "charge", "unit": uid, "charger": None, "result": "cannot_charge"})
                self._result(uid, {"a": "charge", "status": "failed", "reason": "cannot_charge"})
                continue
            near = [c for c in self.chargers if abs(c["x"] - unit["x"]) + abs(c["y"] - unit["y"]) <= 1]
            charger = next((c for c in near if c["id"] not in taken), None)
            if charger is None:
                events.append({"type": "charge", "unit": uid, "charger": None, "result": "no_charger"})
                self._result(uid, {"a": "charge", "status": "failed",
                                   "reason": "charger_taken" if near else "no_charger_beside"})
                continue
            taken.add(charger["id"])
            before = unit["energy"]
            unit["energy"] = min(self._max(uid, "energy"), unit["energy"] + self.rules["charger"]["rate"])
            self._ledger(uid, 4, unit["energy"] - before)
            events.append({"type": "charge", "unit": uid, "charger": charger["id"], "result": "charged",
                           "gained": unit["energy"] - before,
                           "energy": unit["energy"]})
            self._result(uid, {"a": "charge", "status": "ok", "charger": charger["id"],
                               "gain": unit["energy"] - before,
                               "overflow": before + self.rules["charger"]["rate"] - unit["energy"]})

    def _drain(self, acting: set[str], busy: set[str], events: list) -> None:
        """`busy` robots (moved, or hit) pay their action's energy; every robot that had energy at the turn's start
        (`acting`) pays `drain`."""
        for uid in sorted(acting):
            unit = self.units.get(uid)
            if unit is None or unit["energy"] is None:
                continue
            stats = self.rules["kinds"][unit["kind"]]
            action = min(unit["energy"], stats["action_drain"] if uid in busy else 0)
            idle = min(unit["energy"] - action, stats["drain"])
            self._ledger(uid, 2, action)
            self._ledger(uid, 3, idle)
            unit["energy"] -= action + idle
            if unit["energy"] == 0:
                events.append({"type": "stopped", "unit": uid})

    def _damage(self, hits: list[tuple], events: list) -> None:
        """Phase C: `hits` are (attacker, target) for attacks or (attacker, target, damage) for dash strikes and
        pulses, landing in the per-player drawn order of the attackers (a pulse's targets by id)."""
        by_attacker: dict[str, list] = {}
        for hit in hits:
            by_attacker.setdefault(hit[0], []).append(hit)
        fallen: list[tuple[dict, str]] = []                   # (unit at 0, the hit that took it there), in order
        for uid, hit in [(u, h) for u in self._unit_order("attacks", by_attacker) for h in sorted(by_attacker[u])]:
            target = self.units[hit[1]]
            before = target["hp"]
            amount = hit[2] if len(hit) > 2 else self._stats(self.units[uid]["kind"])["attack"]
            dealt = min(before, amount)
            target["hp"] -= dealt
            by = self.dealt.setdefault(target["id"], {})
            by[self.units[uid]["owner"]] = by.get(self.units[uid]["owner"], 0) + dealt
            self.damage_dealt[self.units[uid]["owner"]] += dealt
            events.append({"type": "damage", "unit": uid, "target": target["id"], "amount": dealt})
            self._mark_attack(uid, "dmg", dealt)
            if before > 0 and target["hp"] == 0:
                fallen.append((target, uid))
        for target, uid in fallen:                            # credit once every hit of the turn has landed
            by = self.dealt[target["id"]]
            victim = target["owner"]
            most = max(by.values())
            leaders = [player for player, amount in sorted(by.items()) if amount == most]
            killer = self._order(f"credit:{target['id']}", leaders)[0]
            share = 1 - self.credited[victim]                 # an avatar: what is left of the player's 1
            if target["kind"] != "avatar":
                share = min(share, Fraction(self.rules["kinds"][target["kind"]]["price"], self.squad_value[victim]))
            self.kills[killer] += share
            self.credited[victim] += share
            if target["kind"] == "avatar":                    # its robots still on the map go with it
                left = [u for u in self.units.values() if u["owner"] == victim and u["kind"] != "avatar"
                        and u["hp"] > 0]
                points = self.rules["score"]["avatar_points"] + sum(robot_points(self.rules, u["kind"]) for u in left)
            else:
                points = robot_points(self.rules, target["kind"])
            self.kill_points[killer] += points
            events.append({"type": "kill", "unit": uid, "target": target["id"], "player": killer,
                           "points": points, "share": str(share),
                           "damage_by": {str(p): a for p, a in sorted(by.items())},
                           "decided_by": "damage" if len(leaders) == 1 else "draw"})
            self._mark_attack(uid, "fatal", True)            # this hit took the target to 0 (the credit: kill event)

    def _mark_attack(self, uid: str, key: str, value) -> None:
        for entry in self.record["units"].get(uid, {}).get("res", []):
            if entry["a"] == "attack":
                entry[key] = value

    def _zone(self, events: list) -> None:
        cells = [(c["x"], c["y"]) for c in self.chargers]
        announced = zone.advance(self.zone, self.rows, self.rules["zone"], self.turn, cells)
        if self.rules["zone"].get("min_chargers"):
            for phase, drawn in announced:   # the replay keeps each new next zone's usable chargers and the minimum
                events.append({"type": "zone_next", "phase": phase, "next": drawn,
                               "min_chargers": zone.min_chargers(self.rules["zone"], phase),
                               "usable_chargers": zone.usable_chargers(self.rows, drawn, cells)})
        area, hurt = self.zone["rect"], zone.damage(self.rules["zone"], self.zone["phase"])
        sudden = zone.sudden_death(self.zone, self.rules["zone"], self.turn)
        for unit in self.units.values():
            outside = not (area["x0"] <= unit["x"] <= area["x1"] and area["y0"] <= unit["y"] <= area["y1"])
            amount = sudden if sudden else hurt if outside else 0
            if amount and unit["hp"] > 0:
                dealt = min(unit["hp"], amount)
                unit["hp"] -= dealt
                events.append({"type": "zone_damage", "target": unit["id"], "amount": dealt}
                              | ({"sudden_death": True} if sudden else {}))

    def _repairs(self, orders: dict[str, dict], moved: set[str], hit: set[str], events: list) -> None:
        """Each acting avatar's repair this turn (after the damage): progress, an interruption or the repair done."""
        rules = self.rules["avatar"]
        for aid in sorted(uid for uid, unit in self.units.items() if unit["kind"] == "avatar"):
            order, avatar = orders.get(aid, {}), self.units[aid]
            under_way = self.repairs.pop(aid, None)
            if under_way and order.get("repair") != under_way["robot"]:
                self.record["repair_end"].append({"unit": aid, "robot": under_way["robot"], "turns": under_way["turns"],
                                                  "reason": "other_robot" if "repair" in order else
                                                  "other_order" if order else "no_order"})
            if "repair" not in order:
                continue
            robot = self.units.get(order["repair"])
            event = {"type": "repair", "unit": aid, "robot": order["repair"]}
            entry = {"a": "repair", "robot": order["repair"]}
            if robot is None or robot["owner"] != avatar["owner"] or robot["kind"] == "avatar":
                events.append(event | {"result": "no_robot"})
                self._result(aid, entry | {"status": "failed", "reason": "no_robot"})
            elif abs(robot["x"] - avatar["x"]) + abs(robot["y"] - avatar["y"]) != 1:
                events.append(event | {"result": "not_beside"})
                self._result(aid, entry | {"status": "failed", "reason": "not_beside"})
            elif aid in hit or robot["id"] in hit or robot["id"] in moved:
                causes = [cause for cause, true in (("avatar hit", aid in hit), ("robot hit", robot["id"] in hit),
                                                    ("robot moved", robot["id"] in moved)) if true]
                events.append(event | {"result": "interrupted", "causes": causes})
                lost = under_way["turns"] if under_way and under_way["robot"] == robot["id"] else 0
                self._result(aid, entry | {"status": "interrupted", "reason": causes, "lost": lost})
            else:
                turns = (under_way["turns"] if under_way and under_way["robot"] == robot["id"] else 0) + 1
                if turns < rules["repair_turns"]:
                    self.repairs[aid] = {"robot": robot["id"], "turns": turns}
                    events.append(event | {"result": "progress", "turns": turns, "of": rules["repair_turns"]})
                    self._result(aid, entry | {"status": "progress", "turns": turns})
                    continue
                max_hp, max_energy = self._max(robot["id"], "hp"), self._max(robot["id"], "energy")
                heal = math.ceil(max_hp * rules["repair_hp_fraction"] - 1e-9)
                hp, energy = robot["hp"], robot["energy"]
                robot["hp"] = min(max_hp, hp + heal)
                robot["energy"] = min(max_energy, energy + rules["repair_energy"])
                self._ledger(robot["id"], 5, robot["energy"] - energy)
                events.append(event | {"result": "repaired", "hp": robot["hp"], "energy": robot["energy"],
                                       "hp_gained": robot["hp"] - hp, "hp_overflow": hp + heal - robot["hp"],
                                       "energy_gained": robot["energy"] - energy,
                                       "energy_overflow": energy + rules["repair_energy"] - robot["energy"]})
                self._result(aid, entry | {"status": "done", "turns": turns, "hp": robot["hp"] - hp,
                                           "hp_overflow": hp + heal - robot["hp"],
                                           "energy": robot["energy"] - energy,
                                           "energy_overflow": energy + rules["repair_energy"] - robot["energy"]})

    def _remove_dead(self, events: list) -> None:
        for uid in [uid for uid, u in self.units.items() if u["hp"] <= 0]:
            events.append({"type": "destroyed", "unit": uid})
            self._gone(uid)
        for player in range(self.n):                          # no avatar: the player is out, its robots removed
            if self.out_turn[player] is None and f"{player}-avatar" not in self.units:
                self._out(player, "destroyed", events)

    def _gone(self, uid: str) -> None:
        """Take unit `uid` off the map; its energy ledger keeps the energy it had, a repair under way is recorded."""
        row = self.record.get("energy", {}).get(uid)
        if row is not None:
            row[6] = self.units[uid]["energy"]
        del self.units[uid]
        under_way = self.repairs.pop(uid, None)
        if under_way and self.record:
            self.record["repair_end"].append({"unit": uid, "robot": under_way["robot"], "turns": under_way["turns"],
                                              "reason": "avatar_gone"})

    def _out(self, player: int, reason: str, events: list) -> None:
        if self.out_turn[player] is None:
            self.out_turn[player], self.out_reason[player] = self.turn, reason
            for uid in [uid for uid, u in self.units.items() if u["owner"] == player]:
                self._swept.add(uid)
                self._gone(uid)
            events.append({"type": "out", "player": player, "reason": reason})

    def step(self, orders: list[dict], faults: list[int] | None = None) -> dict:
        """Resolve one turn. `orders[i]` is player i's decoded orders ({} when absent, late or malformed);
        `faults` are players the runner put out for repeated protocol failures this turn. Returns the turn's frame;
        the turn's facts and reasons are left in `record` (for the replay only: no player ever sees them)."""
        if self.done:
            raise RuntimeError("the match is over")
        self.turn += 1
        events: list[dict] = []
        self.record = {"units": {}, "energy": {}, "blinks": [], "pulses": [], "repair_end": []}
        self._swept: set[str] = set()                         # units removed this turn because their player went out
        for player in faults or []:
            self._out(player, "fault", events)
        acting = {uid for uid, unit in self.units.items() if unit["energy"] is None or unit["energy"] > 0}
        flat = {uid: order for player_orders in orders for uid, order in player_orders.items()
                if uid in self.units}
        start = {uid: (u["x"], u["y"]) for uid, u in self.units.items()}
        self.record["energy"] = {uid: [u["energy"], 0, 0, 0, 0, 0, None]
                                 for uid, u in sorted(self.units.items()) if u["energy"] is not None}
        for uid in sorted(flat):
            entry = {"req": flat[uid], "res": []}
            if "error" in flat[uid]:
                self.program_errors[uid] = self.program_errors.get(uid, 0) + 1
                events.append({"type": "program_error", "unit": uid, "problem": flat[uid]["error"]})
                entry["idle"] = "program_error"
            elif uid not in acting:
                entry["idle"] = "stopped"
            elif self.stunned.get(uid, -1) >= self.turn:
                entry["idle"] = "stunned"
            self.record["units"][uid] = entry
        flat = {uid: order for uid, order in flat.items()
                if uid in acting and self.stunned.get(uid, -1) < self.turn}
        for uid in [u for u, t in self.stunned.items() if t <= self.turn]:
            del self.stunned[uid]
        allowed = {uid: self._steps(uid) for uid in self.units}
        blinked, strikes = self._blinks(flat, events)
        moved = self._moves(flat, events)
        pulsed = self._pulses(flat, events)
        hits = self._attacks(flat, events, start) + strikes + pulsed
        self._charges(flat, events)
        self._damage(hits, events)
        self._remove_dead(events)
        self._repairs(flat, moved | blinked, {hit[1] for hit in hits}, events)
        self._drain(acting, moved | {hit[0] for hit in hits}, events)
        self._zone(events)
        self._remove_dead(events)
        for uid, steps in allowed.items():                   # fractional speed: carry the remainder
            speed = Fraction(str(self._stats(self.units[uid]["kind"])["speed"])) if uid in self.units else None
            if speed is not None and speed.denominator != 1:
                self.pace[uid] = self.pace.get(uid, Fraction(0)) + speed - steps
        if sum(t is None for t in self.out_turn) <= 1 or self.turn >= self.rules["max_turns"]:
            self.done = True
        self.record["kills"] = [{k: e[k] for k in ("unit", "target", "player", "points", "decided_by", "damage_by")}
                                for e in events if e["type"] == "kill"]
        self._close_record(allowed)
        return {"turn": self.turn, "events": events} | self.frame()

    def _close_record(self, allowed: dict) -> None:
        """Finish the turn record: each unit's effective order (what really happened), the steps it was allowed,
        the energy after the turn, and each blink's strike."""
        for uid, entry in self.record["units"].items():
            effective = {}
            for res in entry["res"]:
                if res["a"] == "move":
                    res["allowed"] = allowed.get(uid)
                    if res["done"]:
                        effective["move"] = entry["req"]["move"][:res["done"]]
                elif res["a"] == "attack" and res["status"] == "hit" and res.get("via") != "dash":
                    effective["attack"] = res["target"]
                elif res["a"] == "blink" and res["status"] == "ok":
                    effective["blink"] = res["to"]
                elif res["a"] == "pulse" and res["status"] == "ok":
                    effective["pulse"] = True
                elif res["a"] == "charge" and res["status"] == "ok":
                    effective["charge"] = True
                elif res["a"] == "repair" and res["status"] in ("progress", "done"):
                    effective["repair"] = res["robot"]
            entry["eff"] = effective
            if not entry["res"]:
                del entry["res"]
        for uid, row in self.record["energy"].items():
            if uid in self.units:
                row[6] = self.units[uid]["energy"]
        for blink in self.record["blinks"]:                  # the strike, joined from the attack it carried
            strike = next((r for r in self.record["units"][blink["unit"]].get("res", []) if r["a"] == "attack"),
                          None)
            if strike is not None:
                blink["strike"] = {k: strike[k] for k in ("target", "status", "reason", "dmg", "fatal", "d2")
                                   if k in strike}

    def state(self) -> dict:
        """Everything the rest of the match depends on (STATE_COVERAGE), as plain JSON values: what `state_sha256`
        hashes after every turn. The map and the chargers never change (the replay header has them)."""
        return {"turn": self.turn, "done": self.done,
                "units": [dict(u) for u in sorted(self.units.values(), key=lambda u: u["id"])],
                "pace": {uid: str(f) for uid, f in sorted(self.pace.items())},
                "blink_ready": dict(sorted(self.blink_ready.items())),
                "pulse_ready": dict(sorted(self.pulse_ready.items())),
                "stunned": dict(sorted(self.stunned.items())), "stun_immune": dict(sorted(self.stun_immune.items())),
                "last_blinks": deepcopy(self.last_blinks), "last_pulses": deepcopy(self.last_pulses),
                "repairs": {aid: dict(r) for aid, r in sorted(self.repairs.items())},
                "dealt": {uid: {str(p): a for p, a in sorted(by.items())} for uid, by in sorted(self.dealt.items())},
                "kills": [str(k) for k in self.kills], "credited": [str(c) for c in self.credited],
                "squad_value": list(self.squad_value),
                "kill_points": list(self.kill_points), "damage_dealt": list(self.damage_dealt),
                "zone": json.loads(json.dumps(self.zone, sort_keys=True, default=str)),
                "out_turn": list(self.out_turn), "out_reason": list(self.out_reason), "invalid": list(self.invalid),
                "program_errors": dict(sorted(self.program_errors.items()))}

    def state_sha256(self) -> str:
        return hashlib.sha256(json.dumps(self.state(), sort_keys=True, separators=(",", ":")).encode()).hexdigest()

    # ---- replay and result ----

    def header(self) -> dict:
        return {"rules_version": self.rules["version"], "seed": self.seed, "players": self.n, "rows": self.rows,
                "spawns": self.spawns, "chargers": deepcopy(self.chargers), "max_turns": self.rules["max_turns"],
                "roster": deepcopy(self.roster), "gold": deepcopy(self.gold)}

    def frame(self) -> dict:
        frame = {"units": [dict(u) for u in sorted(self.units.values(), key=lambda u: u["id"])],
                 "zone": dict(self.zone["rect"]), "zone_next": self.zone["next"] and dict(self.zone["next"]),
                 "out": list(self.out_turn)}
        if self.stunned:                                  # units still stunned: unit id -> its last void turn
            frame["stunned"] = dict(sorted(self.stunned.items()))
        return frame

    def ranking(self) -> tuple[list[int], list[str]]:
        """The match's strict ranking (v0.6, user decisions 2026-10-18/19): each player's place (1 = first, no two
        alike) and what decided it. Players still in when the last turn was resolved rank above everyone out; then
        later out above earlier out, players out on the same turn forming one tier (an invalid submission is out at
        turn 0). Inside a tier: more kill points, then more damage dealt to enemy units, then a draw of the last
        turn (purpose "rank"), recorded as the basis."""
        place, basis, _ = self._ranking()
        return place, basis

    def _ranking(self) -> tuple[list[int], list[str], list[dict]]:
        """`ranking` plus each player's details (the records' reasons): its tier (`tier_end`: the turn it went out,
        or the last turn + 1 when still in), kill points, damage, its place in the tier's draw (null when alone)
        and the basis."""
        last = self.turn + 1
        ends = [t if t is not None else last for t in self.out_turn]
        place, basis = [0] * self.n, [""] * self.n
        draws: list[int | None] = [None] * self.n
        better = 0
        for end in sorted(set(ends), reverse=True):
            tier = [p for p in range(self.n) if ends[p] == end]
            drawn = {p: i for i, p in enumerate(self._order(f"rank:{end}", tier))}
            if len(tier) > 1:
                for p in tier:
                    draws[p] = drawn[p]
            ordered = sorted(tier, key=lambda p: (-self.kill_points[p], -self.damage_dealt[p], drawn[p]))
            for i, p in enumerate(ordered):
                place[p] = better + i + 1
                if len(tier) == 1:
                    basis[p] = "survived" if end == last else "out turn"
                else:
                    near = [q for q in tier if q != p]
                    if all(self.kill_points[q] != self.kill_points[p] for q in near):
                        basis[p] = "kill points"
                    elif all((self.kill_points[q], self.damage_dealt[q]) != (self.kill_points[p], self.damage_dealt[p])
                             for q in near):
                        basis[p] = "damage"
                    else:
                        basis[p] = "draw"
            better += len(tier)
        detail = [{"tier_end": ends[p], "still_in": self.out_turn[p] is None, "kill_points": self.kill_points[p],
                   "damage": self.damage_dealt[p], "draw": draws[p], "basis": basis[p]} for p in range(self.n)]
        return place, basis, detail

    def result(self) -> dict:
        """Score (v0.6): rank points `score.rank_points` x (players placed below) plus kill points. `survival` (the
        old survival points) and `kill_share` (the old share by price) stay as diagnostics."""
        n, last = self.n, self.turn + 1
        place, basis, detail = self._ranking()
        rank_points = [self.rules["score"]["rank_points"] * (n - r) for r in place]
        ends = [t if t is not None else last for t in self.out_turn]   # standing at the end: later than any out
        ranks = [1 + sum(other > mine for other in ends) for mine in ends]
        survival = [Fraction(n - r) - Fraction(ranks.count(r) - 1, 2) for r in ranks]
        return {"score": [r + k for r, k in zip(rank_points, self.kill_points)], "rank": place, "rank_basis": basis,
                "rank_detail": detail,
                "rank_points": rank_points, "kill_points": list(self.kill_points),
                "damage": list(self.damage_dealt), "survival": [float(x) for x in survival],
                "kill_share": [str(k) for k in self.kills],
                "out_turn": list(self.out_turn), "out_reason": list(self.out_reason), "invalid": list(self.invalid),
                "program_errors": dict(sorted(self.program_errors.items())), "turns": self.turn}
