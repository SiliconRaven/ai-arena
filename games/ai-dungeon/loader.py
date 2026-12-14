"""The referee's loader (v0.1): runs one player's submission folder as that player's process, inside its container.

    python -u loader.py SUBMISSION_FOLDER

It reads `squad.json` ({"avatar": program, "robots": [{"kind", "program"}, ...]}), loads every unit's program on its
own (two units running the same file get two separate copies of the module), and for each observation line on stdin
calls the `step(obs, memory)` (or `step(obs, memory, team)`) of every live unit (the avatar first, then the robots in
slot order), then writes the player's one answer line `{"turn", "orders", "errors"}` (docs/DESIGN.md "bot 协议").
Standard library only; imports nothing from the referee, since only this file and the submission folder are in the
container.

- `obs` is the player's observation (the whole team's shared view) plus `me`, the robot's id; each robot gets its own
  copy. `memory` is whatever that robot's `step` returned last time (None at first), kept in this process as plain
  Python; robots never see each other's memory. After every good step the loader pickles the returned memory (charged
  to that unit's share; about 0.3 ms for an explored 80 x 60 map and some paths): a memory that cannot be pickled
  makes the step fail. When a step fails, the unit's memory goes back to that snapshot before its next step, so a step
  that changed its memory in place and then failed leaves no trace (also charged to the unit). Each program's module
  is registered in sys.modules under its own name, so that instances of classes it defines can be pickled.
- `team` (v0.9, docs/DESIGN.md 已定 2026-10-22) is the player's team memory: one dict, {} at first, the same object
  for the whole match, handed to every unit whose `step` takes a third positional argument (found once, when its
  program is loaded: `takes_team`), in the call order above, so a unit sees what the units before it wrote this turn.
  Units mutate it in place; it is never returned. After such a unit's good step the loader pickles `team` too
  (charged to that unit, like its memory; a team memory that cannot be pickled fails the step); when such a unit's
  step fails, `team` goes back at once, in place, to the snapshot taken after the last good step that had it (or to
  {} if that snapshot cannot be read back), so a failed step leaves no trace in it either (charged to the failing
  unit). Units whose `step` takes two parameters never get it and never pay for it. It has no size limit of its own:
  like every memory it counts against the process's memory, and its pickling against each unit's share.
- `step` returns `(order, memory)`; `order` is `{"move": ...}`, `{"attack": id}`, `{"charge": True}`,
  `{"repair": robot id}` (the avatar), `{"blink": [x, y]}`, `{"pulse": True}`, `{}` or None
  (wait).
- Time: each live robot gets an equal share of `program_time_share` of the turn's limit; loading its program counts
  against its first share. A robot that raises, returns something malformed, or runs over its share waits this turn
  and is listed in "errors" (its memory is the one of its last good step); the other robots are not affected. Where the system has
  interval timers (Linux, so in the official container) an overrunning step is interrupted; elsewhere it runs to the
  end and its result is thrown away, so a step that never returns stalls the whole player there.
- While programs run, their stdin is empty and what they write to stdout or stderr is caught per unit: once the
  unit is done, the loader writes it to stderr as one line, DEBUG_TAG and then JSON {"turn", "unit", "program",
  "phase", "text", "dropped"}: `phase` is "load" while its program is loaded, else "step"; at most MAX_DEBUG
  characters per unit, turn and phase are kept, `dropped` counts the rest. A failed step's traceback goes out the
  same way with phase "error". No unit can read another's output; the answer channel stays clean.
- Usage, for the record only (it changes nothing in the match): each answer carries `"usage"`: `ms`, each unit's time
  this turn in milliseconds, measured over exactly what its share is charged for (loading its program, restoring its
  memory, its step, pickling its memory and the team memory, restoring the team memory after its failed step), and
  `peak_kb`, the process's peak memory so far (`ru_maxrss` on Linux, the
  peak working set on Windows) and, in a container, `cgroup_peak_kb` (the container's `memory.peak`), None where
  unavailable; `mem`, each unit's memory snapshot size in bytes after its good step this turn (the pickle the
  loader keeps anyway; absent when the step failed); `team_mem`, the size in bytes of the team memory's snapshot at
  the end of the turn (absent while no loaded program takes `team`); `share_ms`, each unit's share this turn;
  `capped`, {unit: steps asked} for a move cut to the unit's steps. All units share the process's memory (rules.json `sandbox.memory` in the official container); running
  out kills the process, which puts the player out.
"""
import importlib.util
import inspect
import json
import os
from pathlib import Path
import pickle
import signal
import sys
import time
import traceback

DIRECTIONS = ("N", "E", "S", "W")
MAX_ID = 64                                               # characters in an attack or repair target
MAX_ERROR = 300                                           # characters of a unit's error text
MAX_ANSWER = 65536                                        # bytes in the answer line: arena/core.py MAX_LINE
MAX_DEBUG = 2000                                          # characters of a unit's output kept per turn and phase
DEBUG_TAG = "#dungeon-lab-debug"                         # starts each of the loader's debug lines on stderr


class Capture:
    """A unit's stdout and stderr while its code runs: keeps the first MAX_DEBUG characters, counts the rest."""

    def __init__(self) -> None:
        self.parts, self.kept, self.dropped = [], 0, 0

    def write(self, text) -> int:
        text = str(text)
        room = max(0, MAX_DEBUG - self.kept)
        if room:
            self.parts.append(text[:room])
            self.kept += min(room, len(text))
        self.dropped += max(0, len(text) - room)
        return len(text)

    def flush(self) -> None:
        pass

    def isatty(self) -> bool:
        return False

    def text(self) -> str:
        return "".join(self.parts)


def debug_line(turn, uid: str, program: str, phase: str, capture: Capture) -> str:
    return DEBUG_TAG + " " + json.dumps({"turn": turn, "unit": uid, "program": program, "phase": phase,
                                         "text": capture.text(), "dropped": capture.dropped}) + "\n"


class Overtime(BaseException):
    """Raised inside a robot's step when its share of the turn is used up."""


def _overtime(signum, frame):
    raise Overtime


class Timer:
    """Interrupts the code inside it after `seconds` where interval timers exist (repeating, so that a step that
    swallows the first interruption gets another)."""

    def __init__(self, seconds: float) -> None:
        self.seconds = seconds

    def __enter__(self):
        if hasattr(signal, "setitimer"):
            signal.setitimer(signal.ITIMER_REAL, max(self.seconds, 0.001), 0.005)
        return self

    def __exit__(self, *exc):
        if hasattr(signal, "setitimer"):
            signal.setitimer(signal.ITIMER_REAL, 0)
        return False


def load_program(folder: Path, program: str, slot: int):
    name = f"robot_program_{slot}"
    spec = importlib.util.spec_from_file_location(name, folder / program)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module                            # so that pickle finds the classes it defines
    spec.loader.exec_module(module)
    if not callable(getattr(module, "step", None)):
        raise TypeError(f"{program} defines no step(obs, memory)")
    return module


def takes_team(step) -> bool:
    """Whether `step` can be called with a third positional argument, the team memory: `step(obs, memory, team)`,
    also with a default or *args. A two-parameter `step` (or one whose signature cannot be read) is called as before."""
    try:
        inspect.signature(step).bind(None, None, None)
    except (TypeError, ValueError):
        return False
    return True


def restore(team: dict, snapshot: bytes) -> None:
    """Put the team memory back to `snapshot`, in place (the dict stays the same object); {} if it cannot be read."""
    try:
        restored = pickle.loads(snapshot)
    except BaseException:
        restored = {}
    team.clear()
    team.update(restored)


def turn_limit(obs: dict) -> float:
    """The player's limit this turn: the observation's `turn_limit` (game/engine.py `turn_limit`)."""
    limit = obs.get("turn_limit")
    if isinstance(limit, (int, float)) and not isinstance(limit, bool):
        return float(limit)
    first, later = obs["rules"]["time_limits"]
    return float(first if obs["turn"] == 0 else later)


def pairs(obs: dict, unit: dict) -> set:
    """The pairs of order keys the unit may give in one turn (game/engine.py `combinations`, from the observation's
    rules): move and attack when its kind's `move_and_attack` is true."""
    stats = obs["rules"]["kinds"].get(unit["kind"], {}) if unit["kind"] != "avatar" else {}
    out = set()
    if stats.get("move_and_attack"):
        out.add(frozenset(("move", "attack")))
    return out


def checked(order, speed: int, allowed: set = frozenset()) -> dict:
    """The order rebuilt from plain values if it is well formed (so that one unit's mistake never spoils the player's
    answer): ids at most MAX_ID characters, a move cut to the unit's `speed` steps (the referee ignores the rest
    anyway), so that a unit's order always serialises to a few dozen bytes. A pair of keys passes only if it is one
    of `allowed`."""
    if order is None:
        return {}
    if isinstance(order, dict) and len(order) == 2 and frozenset(order) in allowed:
        out = {}
        for key in order:
            out |= checked({key: order[key]}, speed)
        return out
    if not isinstance(order, dict) or len(order) > 1:
        raise ValueError(f"order must be a dict with one key (or an allowed pair), got {order!r:.100}")
    if "move" in order:
        steps = order["move"][:speed] if type(order["move"]) is list else [order["move"]]
        if not steps or any(type(step) is not str or step not in DIRECTIONS for step in steps):
            raise ValueError(f"move must be N, E, S, W or a list of them, got {order['move']!r:.100}")
        return {"move": list(steps)}
    for key in ("attack", "repair"):
        if key in order:
            target = order[key]
            if type(target) is not str or len(target) > MAX_ID:
                raise ValueError(f"{key} must be a unit id (a string of at most {MAX_ID} characters), "
                                 f"got {target!r:.100}")
            return {key: target}
    if "blink" in order:
        spot = order["blink"]
        if type(spot) is not list or len(spot) != 2 or any(type(v) is not int for v in spot):
            raise ValueError(f"blink must be [x, y], got {spot!r:.100}")
        return {"blink": list(spot)}
    if "charge" in order:
        if order["charge"] is not True:
            raise ValueError(f"charge must be True, got {order['charge']!r:.100}")
        return {"charge": True}
    if "pulse" in order:
        if order["pulse"] is not True:
            raise ValueError(f"pulse must be True, got {order['pulse']!r:.100}")
        return {"pulse": True}
    if order:
        raise ValueError(f"unknown order {order!r:.100}")
    return {}


def describe(error: BaseException) -> str:
    """A short ASCII text for a unit's error, even when its message cannot be produced."""
    try:
        text = f"{type(error).__name__}: {error}"
    except BaseException:
        text = f"{type(error).__name__} (its message raised)"
    return text.encode("ascii", "backslashreplace").decode("ascii")[:MAX_ERROR]


def answer_line(turn, orders: dict, errors: dict, usage: dict | None = None) -> str:
    """The player's answer; never longer than MAX_ANSWER (the usage report goes first; if it still were, every unit
    waits instead)."""
    line = json.dumps({"turn": turn, "orders": orders, "errors": errors, "usage": usage}) + "\n"
    if len(line) > MAX_ANSWER:
        line = json.dumps({"turn": turn, "orders": orders, "errors": errors, "usage": None}) + "\n"
    if len(line) > MAX_ANSWER:
        line = json.dumps({"turn": turn, "orders": {}, "errors": {uid: "answer too long" for uid in orders | errors}}) + "\n"
    return line


def peak_kb():
    """The process's peak memory in KiB, or None."""
    try:
        import resource
        return int(resource.getrusage(resource.RUSAGE_SELF).ru_maxrss)       # KiB on Linux
    except ImportError:
        pass
    try:
        import ctypes
        from ctypes import wintypes

        class Counters(ctypes.Structure):
            _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD)] + [
                (name, ctypes.c_size_t) for name in ("PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage",
                                                     "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage",
                                                     "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage")]
        counters = Counters()
        counters.cb = ctypes.sizeof(counters)
        current = ctypes.windll.kernel32.GetCurrentProcess
        current.restype = wintypes.HANDLE
        info = ctypes.windll.psapi.GetProcessMemoryInfo
        info.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD]
        if info(current(), ctypes.byref(counters), counters.cb):
            return counters.PeakWorkingSetSize // 1024
    except (AttributeError, OSError):
        pass
    return None


def cgroup_peak_kb():
    """The container's peak memory in KiB (cgroup v2 `memory.peak`), or None outside one."""
    try:
        return int(Path("/sys/fs/cgroup/memory.peak").read_text()) // 1024
    except (OSError, ValueError):
        return None


def speed(obs: dict, unit: dict) -> int:
    """The steps the unit may take this turn: the observation's `steps` (fractional speeds, experiment hook)."""
    if type(unit.get("steps")) is int:
        return unit["steps"]
    rules = obs["rules"]
    return int((rules["avatar"] if unit["kind"] == "avatar" else rules["kinds"][unit["kind"]])["speed"])


def main() -> None:
    folder = Path(sys.argv[1])
    sys.path.insert(0, str(folder))
    answers, observations, log = sys.stdout, sys.stdin, sys.stderr
    sys.stdout, sys.stdin = sys.stderr, open(os.devnull)
    if hasattr(signal, "setitimer"):
        signal.signal(signal.SIGALRM, _overtime)
    squad = json.loads((folder / "squad.json").read_text(encoding="utf-8"))
    paths = {"avatar": squad["avatar"]} | {slot: robot["program"] for slot, robot in enumerate(squad["robots"])}
    programs: dict = {}                                   # "avatar" or slot -> module, or why it failed to load
    teamed: set = set()                                   # slots whose step takes the team memory
    memory: dict = {}
    team: dict = {}                                       # the team memory, one object for the whole match
    team_snapshot = pickle.dumps(team, pickle.HIGHEST_PROTOCOL)   # after the last good step that had it
    snapshots: dict = {}                                  # slot -> its memory pickled after its last good step
    spoiled: set = set()                                  # slots whose last step failed: memory to restore
    for line in observations:
        obs = json.loads(line)
        live = obs["units"]
        share = turn_limit(obs) * obs["rules"]["program_time_share"] / max(1, len(live))
        orders, errors, spent, sizes, capped = {}, {}, {}, {}, {}
        for unit in live:
            uid = unit["id"]
            slot = "avatar" if unit["kind"] == "avatar" else unit["slot"]
            mine = json.loads(line)
            mine["me"] = uid
            loading, output, failure, handed = Capture(), Capture(), None, False
            started = time.perf_counter()
            try:
                with Timer(share):
                    if slot not in programs:
                        try:
                            sys.stdout = sys.stderr = loading
                            programs[slot] = load_program(folder, paths[slot], slot)
                            if takes_team(programs[slot].step):
                                teamed.add(slot)
                        except Overtime:
                            programs[slot] = "loading the program ran out of time"
                            raise
                        except BaseException as error:
                            programs[slot] = f"loading the program failed: {type(error).__name__}: {error}"
                            raise RuntimeError(programs[slot]) from error
                    sys.stdout = sys.stderr = output
                    if isinstance(programs[slot], str):
                        raise RuntimeError(programs[slot])
                    if slot in spoiled:                   # back to the memory of its last good step
                        memory[slot] = pickle.loads(snapshots[slot]) if slot in snapshots else None
                        spoiled.discard(slot)
                    if slot in teamed:
                        handed = True
                        result = programs[slot].step(mine, memory.get(slot), team)
                    else:
                        result = programs[slot].step(mine, memory.get(slot))
                    if not isinstance(result, tuple) or len(result) != 2:
                        raise TypeError(f"step must return (order, memory), got {result!r:.100}")
                    order = checked(result[0], speed(obs, unit), pairs(obs, unit))
                    if isinstance(result[0], dict) and type(result[0].get("move")) is list \
                            and len(result[0]["move"]) > len(order.get("move", ())):
                        capped[uid] = len(result[0]["move"])
                    try:
                        snapshot = pickle.dumps(result[1], pickle.HIGHEST_PROTOCOL)
                    except Overtime:
                        raise
                    except BaseException as error:
                        raise TypeError(f"memory cannot be pickled: {type(error).__name__}: {error}") from error
                    if handed:
                        try:
                            shared = pickle.dumps(team, pickle.HIGHEST_PROTOCOL)
                        except Overtime:
                            raise
                        except BaseException as error:
                            raise TypeError(f"team memory cannot be pickled: {type(error).__name__}: {error}") \
                                from error
                if time.perf_counter() - started > share:
                    raise Overtime
                memory[slot], snapshots[slot] = result[1], snapshot
                if handed:
                    team_snapshot = shared
                sizes[uid] = len(snapshot)
                if order:
                    orders[uid] = order
            except Overtime:
                spoiled.add(slot)
                errors[uid] = f"over its time share ({share * 1000:.0f} ms)"
            except BaseException as error:
                spoiled.add(slot)
                errors[uid] = describe(error)
                failure = Capture()
                try:
                    traceback.print_exc(file=failure)
                except BaseException:
                    pass
            finally:
                sys.stdout = sys.stderr = log
            if uid in errors and handed:                  # its step had the team memory: back to the snapshot
                restore(team, team_snapshot)
            spent[uid] = round((time.perf_counter() - started) * 1000, 3)
            for phase, capture in (("load", loading), ("step", output), ("error", failure)):
                if capture is not None and (capture.kept or capture.dropped):
                    try:
                        log.write(debug_line(obs["turn"], uid, paths.get(slot, "?"), phase, capture))
                    except (OSError, ValueError):
                        pass
        usage = {"ms": spent, "peak_kb": peak_kb(), "cgroup_peak_kb": cgroup_peak_kb(), "mem": sizes,
                 "share_ms": round(share * 1000, 3)} | ({"capped": capped} if capped else {}) \
            | ({"team_mem": len(team_snapshot)} if teamed else {})
        answers.write(answer_line(obs["turn"], orders, errors, usage))
        answers.flush()


if __name__ == "__main__":
    main()
