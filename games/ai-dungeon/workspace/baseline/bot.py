"""A starting squad with shared sight, basic combat and battery management."""
from collections import deque

DIRECTIONS = {"N": (0, -1), "E": (1, 0), "S": (0, 1), "W": (-1, 0)}


def distance(a, b):
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2


def position(unit):
    return unit["x"], unit["y"]


def path_step(start, goal, obs):
    blocked = {position(unit) for unit in obs["units"] + obs["enemies"]}
    queue = deque([(start, None)])
    reached = {start}
    best = start, None
    while queue:
        (x, y), first = queue.popleft()
        if distance((x, y), goal) < distance(best[0], goal):
            best = (x, y), first
        for move, (dx, dy) in DIRECTIONS.items():
            nx, ny = x + dx, y + dy
            tile = nx, ny
            if (0 <= nx < obs["width"] and 0 <= ny < obs["height"] and tile not in reached
                    and tile not in blocked and obs["view"][ny][nx] not in "# "):
                queue.append((tile, first or move))
                reached.add(tile)
    return best[1]


def step(obs, memory, team):
    mine = next(unit for unit in obs["units"] if unit["id"] == obs["me"])
    avatar = next(unit for unit in obs["units"] if unit["kind"] == "avatar")
    here = position(mine)
    is_avatar = mine is avatar
    stats = obs["rules"]["avatar"] if is_avatar else obs["rules"]["kinds"][mine["kind"]]
    if is_avatar:
        team["repair"] = None
        for robot in obs["units"]:
            if (robot is not avatar and distance(here, position(robot)) == 1
                    and (robot["hp"] < robot["max_hp"] / 2 or robot["energy"] == 0)):
                team["repair"] = robot["id"]
                return {"repair": robot["id"]}, memory
    if stats.get("attack", 0):
        in_range = [unit for unit in obs["enemies"] if distance(here, position(unit)) <= stats["range"] ** 2]
        if in_range:
            enemy = min(in_range, key=lambda unit: (unit["kind"] != "avatar", unit["hp"]))
            return {"attack": enemy["id"]}, memory
    if not is_avatar and mine["energy"] < mine["max_energy"] - obs["rules"]["charger"]["rate"]:
        if any(0 <= here[0] + dx < obs["width"] and 0 <= here[1] + dy < obs["height"]
               and obs["view"][here[1] + dy][here[0] + dx] == "C" for dx, dy in DIRECTIONS.values()):
            return {"charge": True}, memory
    if team.get("repair") == mine["id"]:
        return {}, memory
    current = obs["zone"]["current"]
    target = obs["zone"].get("next") or current
    centre = ((target["x0"] + target["x1"]) // 2, (target["y0"] + target["y1"]) // 2)
    goal = centre if is_avatar else position(avatar)
    move = path_step(here, goal, obs)
    return ({"move": move} if move else {}), memory
