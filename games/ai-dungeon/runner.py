"""Run a Robot Squad match with trusted local submissions and the Episode 1 referee."""
from __future__ import annotations

import argparse
from contextlib import ExitStack
from functools import lru_cache
import json
from pathlib import Path
from queue import Empty, Queue
import subprocess
import sys
from threading import Thread

from .game.engine import Game, load_rules, squad_problem

ROOT = Path(__file__).resolve().parent
MAX_LINE = 65536


def load_squad(folder: Path, rules: dict) -> dict:
    with (folder / "squad.json").open("rb") as file:
        raw = file.read(MAX_LINE + 1)
    if len(raw) > MAX_LINE:
        raise ValueError("squad.json exceeds 64 KiB")
    squad = json.loads(raw.decode("utf-8"))
    problem = squad_problem(squad, rules)
    if problem:
        raise ValueError(problem)
    for source in {squad["avatar"], *(robot["program"] for robot in squad["robots"])}:
        path = (folder / source).resolve()
        if (len(source) > 200 or Path(source).is_absolute() or path.suffix != ".py"
                or not path.is_relative_to(folder) or not path.is_file()):
            raise ValueError("squad programs must be Python files in the submission directory")
    return squad


class Seat:
    def __init__(self, folder: Path):
        self.proc = subprocess.Popen([sys.executable, "-I", "-B", "-u", "-X", "utf8", str(ROOT / "loader.py"), str(folder)],
                                     cwd=folder, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL)
        self.requests = Queue()
        self.answers = Queue()
        self.closed = False
        self.reader = Thread(target=self._serve, daemon=True)
        self.reader.start()

    def _serve(self):
        while (request := self.requests.get()) is not None:
            try:
                self.proc.stdin.write(request)
                self.proc.stdin.flush()
                line = self.proc.stdout.readline(MAX_LINE + 1)
                if not line.endswith(b"\n") or len(line) > MAX_LINE:
                    line = None
            except (OSError, ValueError):
                line = None
            self.answers.put(line)
            if line is None:
                break

    def order(self, observation: str, limit: float) -> str:
        if self.closed:
            raise ValueError("program unavailable")
        self.requests.put(observation.encode("utf-8"))
        try:
            line = self.answers.get(timeout=max(5.0, limit))
        except Empty:
            line = None
        if line is None:
            self.close()
            raise ValueError("program stopped, timed out, or exceeded the response limit")
        return line.decode("utf-8")

    def close(self):
        if self.closed:
            return
        self.closed = True
        self.requests.put(None)
        if self.proc.poll() is None:
            self.proc.kill()
        self.proc.wait()
        self.reader.join(timeout=.25)
        if not self.reader.is_alive():
            self.proc.stdin.close()
            self.proc.stdout.close()


def run(bots: list[tuple[str, Path]], seed: int) -> dict:
    """Step 2–10 trusted squads and return the native replay with no local paths or logs."""
    rules = load_rules()
    if not rules["min_players"] <= len(bots) <= rules["max_players"]:
        raise ValueError("choose 2 to 10 squads")
    if type(seed) is not int:
        raise ValueError("seed must be an integer")
    folders = [Path(folder).resolve() for _, folder in bots]
    squads = [load_squad(folder, rules) for folder in folders]
    game = Game(squads, seed, rules)
    header = game.header() | {"rules": rules, "names": [str(name) for name, _ in bots],
                              "programs": [folder.name for folder in folders]}
    frames = [{"turn": 0, "events": [], **game.frame()}]
    sight = game._sight

    @lru_cache(maxsize=4096)
    def cached(kind, x, y):
        return sight({"kind": kind, "x": x, "y": y})

    game._sight = lambda unit: cached(unit["kind"], unit["x"], unit["y"])

    with ExitStack() as cleanup:
        seats = []
        for folder in folders:
            seat = Seat(folder)
            cleanup.callback(seat.close)
            seats.append(seat)
        strikes = [0] * len(seats)
        while not game.done:
            orders, faults = [{} for _ in seats], []
            for side, seat in enumerate(seats):
                if game.out_turn[side] is not None:
                    continue
                try:
                    orders[side] = game.decode(side, seat.order(game.encode(side), game.limit(side)))
                except (TypeError, ValueError):
                    strikes[side] += 1
                    if strikes[side] >= rules["max_strikes"]:
                        faults.append(side)
            frames.append(game.step(orders, faults))
    return {"header": header, "frames": frames, "result": game.result()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folders", type=Path, nargs="+", help="two to ten submission directories")
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--output", type=Path, help="write a JSON replay")
    args = parser.parse_args()
    recording = run([(folder.name, folder) for folder in args.folders], args.seed)
    if args.output:
        args.output.write_text(json.dumps(recording, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
    print(json.dumps(recording["result"], ensure_ascii=False, separators=(",", ":")))


if __name__ == "__main__":
    main()
