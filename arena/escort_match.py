"""Compile and run local AI Escort (4v4v4) matches with flexible 12-seat lineups."""
from __future__ import annotations

import asyncio
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import uuid

from arena import ROOT, native_match

BUILTIN_STYLES = (
    {"id": "starter", "name": "起手模板 (starter)", "short": "starter", "version": "官方起手模板"},
    {"id": "tier1_weak", "name": "1档陪练 · 新兵", "short": "T1-新兵", "version": "内置陪练"},
    {"id": "tier2_mid", "name": "2档陪练 · 正规", "short": "T2-正规", "version": "内置陪练"},
    {"id": "tier3_strong", "name": "3档陪练 · 猎人", "short": "T3-猎人", "version": "内置陪练"},
    {"id": "tier4_master", "name": "4档陪练 · 大师", "short": "T4-大师", "version": "内置最高档陪练"},
)
BUILTIN_BY_ID = {row["id"]: row for row in BUILTIN_STYLES}
PERMS_6 = (
    (0, 1, 2), (1, 2, 0), (2, 0, 1),
    (0, 2, 1), (1, 0, 2), (2, 1, 0),
)
DECISION_SECONDS = 5.0
MATCH_SECONDS = 600.0
REFEREE_LINE_BYTES = 4 * 1024 * 1024
RESPONSE_BYTES = 2048
EXE = native_match.EXE


def _cpp_flags() -> tuple[str, ...]:
    flags = list(native_match.COMPILER_FLAGS)
    if os.name == "nt":
        flags.append("-static")
    return tuple(flags)


def load_maps(game_root: Path) -> list[dict]:
    doc = json.loads((game_root / "game" / "maps.json").read_text(encoding="utf-8"))
    order = doc.get("order") or list((doc.get("maps") or {}).keys())
    maps = doc.get("maps") or {}
    return [{"id": mid, "name": (maps.get(mid) or {}).get("name", mid)} for mid in order]


def _engine_digest(game_root: Path, flags: tuple[str, ...]) -> hashlib._Hash:
    digest = hashlib.sha256(json.dumps([native_match.compiler(), list(flags)]).encode("utf-8"))
    native = game_root / "native"
    paths = [
        native / "seat_referee.cpp",
        native / "seat_worker.cpp",
        *sorted((native / "include").glob("*.hpp")),
        *sorted((native / "bots").glob("*.hpp")),
    ]
    for path in paths:
        digest.update(path.relative_to(game_root).as_posix().encode("utf-8") + b"\0" + path.read_bytes() + b"\0")
    return digest


def build_referee(game_root: Path, cache: Path) -> Path:
    flags = _cpp_flags()
    digest = _engine_digest(game_root, flags).hexdigest()[:16]
    out = cache.resolve() / f"referee-{digest}"
    target = out / ("seat_referee" + EXE)
    if target.is_file():
        return target
    out.mkdir(parents=True, exist_ok=True)
    partial = out / f".seat_referee.{uuid.uuid4().hex}.part{EXE}"
    cmd = [native_match.compiler(), *flags, f"-I{game_root}", str(game_root / "native" / "seat_referee.cpp"), "-o", str(partial)]
    built = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=300)
    if built.returncode:
        partial.unlink(missing_ok=True)
        raise native_match.CompileError("编译 AI Escort 裁判失败:\n" + (built.stdout + built.stderr)[-65536:])
    native_match.install(partial, target)
    return target


def build_seat_worker(bot_folder: Path, game_root: Path, cache: Path) -> Path:
    folder = bot_folder.resolve(strict=True)
    bot_cpp = folder / "bot.cpp"
    if not bot_cpp.is_file():
        raise native_match.CompileError(f"程序文件夹中缺少 bot.cpp: {folder}")
    flags = _cpp_flags()
    digest = _engine_digest(game_root, flags)
    for path in sorted(p for p in folder.rglob("*") if p.is_file()):
        digest.update(path.relative_to(folder).as_posix().encode("utf-8") + b"\0" + path.read_bytes() + b"\0")
    out = cache.resolve() / f"seat-{digest.hexdigest()[:16]}"
    target = out / ("seat_worker" + EXE)
    if target.is_file():
        return target
    out.mkdir(parents=True, exist_ok=True)
    stage = os.name == "nt" and not str(folder).isascii()
    with tempfile.TemporaryDirectory(prefix="build-", dir=out) as temporary:
        partial = Path(temporary) / target.name
        include_dir = folder
        if stage:
            staged = Path(temporary) / "source"
            shutil.copytree(folder, staged)
            include_dir = staged
        cmd = [
            native_match.compiler(), *flags,
            f"-I{game_root}",
            f"-I{game_root / 'workspace'}",
            f"-I{include_dir}",
            str(game_root / "native" / "seat_worker.cpp"),
            "-o", str(partial),
        ]
        built = subprocess.run(cmd, cwd=game_root, capture_output=True, text=True, errors="replace", timeout=300)
        if built.returncode:
            raise native_match.CompileError((built.stdout + built.stderr)[-65536:])
        native_match.install(partial, target)
    return target


def _infer_team_name(team_idx: int, seat_ids: list[str], entrants: dict[str, dict]) -> str:
    if seat_ids == ["astra", "sol", "stepfun", "glm"]:
        return "GPT 队"
    if seat_ids == ["neon", "carbon", "kimi", "deepseek"]:
        return "Gemini 队"
    if seat_ids == ["fable", "opus", "qwen", "minimax"]:
        return "Claude 队"
    if len(set(seat_ids)) == 1:
        only = seat_ids[0]
        if only in ("self", "my-bot"):
            return "我的战队"
        if only in BUILTIN_BY_ID:
            return BUILTIN_BY_ID[only]["name"]
        if only in entrants:
            return f"{entrants[only]['name']} ×4"
    if any(s in ("self", "my-bot") for s in seat_ids):
        return f"我的队伍 {team_idx + 1}"
    teams = {entrants[s].get("team") for s in seat_ids if s in entrants and entrants[s].get("team")}
    if len(teams) == 1 and all(s in entrants for s in seat_ids):
        return f"{next(iter(teams))} 队"
    return f"队伍 {team_idx + 1}"


def resolve_lineup(game, teams: list[list[str]], *, bot_folder: str | Path | None = None,
                   team_names: list[str] | None = None) -> dict:
    if not isinstance(teams, (list, tuple)) or len(teams) != 3:
        raise ValueError("AI Escort 需要 3 支队伍")
    entrants = {row["id"]: row for row in game.competitors()}
    resolved_bot: Path | None = None
    needs_self = any(seat in ("self", "my-bot") for team in teams for seat in (team if isinstance(team, (list, tuple)) else []))
    if needs_self:
        raw = bot_folder or (game.root / "workspace/my-bot")
        folder = Path(raw).expanduser().resolve()
        if folder == ROOT / "my-bot" and not folder.exists():
            folder = game.root / "workspace/my-bot"
        if not (folder / "bot.cpp").is_file():
            raise ValueError("你的程序文件夹中必须有 bot.cpp")
        resolved_bot = folder

    slots = []
    names = []
    for t_idx, raw_team in enumerate(teams):
        if not isinstance(raw_team, (list, tuple)) or len(raw_team) != 4 or any(not isinstance(s, str) for s in raw_team):
            raise ValueError(f"第 {t_idx + 1} 支队伍必须恰好选择 4 个席位")
        custom_name = (team_names[t_idx].strip() if team_names and t_idx < len(team_names) and isinstance(team_names[t_idx], str) else "")
        names.append((custom_name or _infer_team_name(t_idx, list(raw_team), entrants)).replace(",", " "))
        for s_idx, sid in enumerate(raw_team):
            pid = t_idx * 4 + s_idx
            if sid in ("self", "my-bot"):
                slots.append({
                    "seat": pid, "team": t_idx, "slot": s_idx, "kind": "code",
                    "id": "self", "label": "我的程序", "folder": resolved_bot,
                    "character": "player", "entrant": "local:my-bot",
                })
            elif sid in BUILTIN_BY_ID:
                info = BUILTIN_BY_ID[sid]
                slots.append({
                    "seat": pid, "team": t_idx, "slot": s_idx, "kind": "builtin",
                    "id": sid, "style": sid, "label": info["short"],
                    "character": "sparring", "entrant": f"bot:{sid}",
                })
            elif sid in entrants:
                row = entrants[sid]
                folder = game.root / "entrants" / sid
                if not (folder / "bot.cpp").is_file():
                    raise ValueError(f"找不到选手 {row['name']} 的 bot.cpp")
                slots.append({
                    "seat": pid, "team": t_idx, "slot": s_idx, "kind": "code",
                    "id": sid, "label": row["name"], "folder": folder,
                    "character": "player", "entrant": f"entrant:{sid}",
                })
            else:
                raise ValueError(f"无效的席位选手 ID: {sid}")
    return {"slots": slots, "team_names": names}


def _replay_seats(slots: list[dict]) -> list[dict]:
    return [
        {
            "seat": s["seat"],
            "team": s["team"],
            "entrant": s["entrant"],
            "character": s["character"],
            "label": s["label"],
            "model": "unknown",
            "harness": "unknown",
        }
        for s in slots
    ]


def _attach_replay_seats(path: Path, seats: list[dict], team_names: list[str]) -> None:
    doc = json.loads(path.read_bytes().decode("utf-8"))
    doc.pop("seats", None)
    if isinstance(doc.get("teams"), list):
        for t_idx, name in enumerate(team_names):
            if t_idx < len(doc["teams"]) and isinstance(doc["teams"][t_idx], dict):
                doc["teams"][t_idx]["name"] = name
    tmp = path.with_suffix(".json.tmp")
    try:
        tmp.write_text(json.dumps({"seats": seats, **doc}, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


async def _run_one_async(referee: Path, workers_by_pid: dict[int, Path], styles: list[str],
                         team_names: list[str], map_id: str, spawn_seats: tuple[int, int, int],
                         seed: int, replay_path: Path, game_root: Path) -> dict:
    procs: list[asyncio.subprocess.Process] = []
    workers: dict[int, asyncio.subprocess.Process] = {}
    try:
        for pid, binary in workers_by_pid.items():
            proc = await asyncio.create_subprocess_exec(
                str(binary), "--map", map_id,
                cwd=str(game_root),
                stdin=asyncio.subprocess.PIPE,
                stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.PIPE,
                limit=RESPONSE_BYTES,
            )
            workers[pid] = proc
            procs.append(proc)

        args = [
            str(referee),
            "--map", map_id,
            "--seats", ",".join(map(str, spawn_seats)),
            "--seed", str(seed),
            "--progs", ",".join("0" if p in workers else "-1" for p in range(12)),
            "--styles", ",".join(styles),
            "--names", "Team0,Team1,Team2",
            "--replay", str(replay_path),
        ]
        ref = await asyncio.create_subprocess_exec(
            *args,
            cwd=str(game_root),
            stdin=asyncio.subprocess.PIPE,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
            limit=REFEREE_LINE_BYTES,
        )
        procs.append(ref)

        async def relay() -> dict:
            last_pid = None
            while True:
                line = await ref.stdout.readline()
                if not line:
                    err = (await ref.stderr.read()).decode("utf-8", "replace").strip()
                    raise RuntimeError(f"裁判异常退出（最后决策席位 {last_pid}）：{err[-1000:]}")
                clean = line.rstrip(b"\r\n")
                if clean.startswith(b"R "):
                    result = json.loads(clean[2:].decode("utf-8"))
                    await ref.wait()
                    return result
                parts = clean.split(b" ", 2)
                if len(parts) == 3 and parts[0] == b"E" and parts[1].isdigit():
                    raise RuntimeError(f"席位 {int(parts[1])} 返回无效决策: {parts[2].decode('utf-8', 'replace')}")
                if len(parts) != 3 or parts[0] != b"Q" or not parts[1].isdigit():
                    raise RuntimeError(f"裁判协议输出异常: {clean[:120]!r}")
                pid = int(parts[1])
                worker = workers.get(pid)
                if worker is None:
                    raise RuntimeError(f"裁判请求了未启动的席位 {pid}")
                worker.stdin.write(parts[2] + b"\n")
                await worker.stdin.drain()
                try:
                    reply = await asyncio.wait_for(worker.stdout.readline(), DECISION_SECONDS)
                except asyncio.TimeoutError as exc:
                    raise RuntimeError(f"席位 {pid} 单步决策超时（>{DECISION_SECONDS:.0f}s）") from exc
                if not reply:
                    werr = (await worker.stderr.read()).decode("utf-8", "replace").strip()
                    raise RuntimeError(f"席位 {pid} 进程提前退出: {werr[-600:]}")
                ref.stdin.write(reply.rstrip(b"\r\n") + b"\n")
                await ref.stdin.drain()
                last_pid = pid

        return await asyncio.wait_for(relay(), MATCH_SECONDS)
    finally:
        for proc in procs:
            if proc.stdin and not proc.stdin.is_closing():
                try:
                    proc.stdin.close()
                except OSError:
                    pass
            if proc.returncode is None:
                try:
                    proc.kill()
                except ProcessLookupError:
                    pass
            try:
                await asyncio.wait_for(proc.wait(), 3.0)
            except asyncio.TimeoutError:
                pass


def play(lineup: dict, games: int, seed: int, progress=lambda _: None, on_match=lambda _: None,
         *, game, map_id: str = "all") -> dict:
    if type(games) is not int or not 1 <= games <= 100000:
        raise ValueError("场数必须是 1–100000 的整数")
    if type(seed) is not int or seed < 0 or seed + games - 1 > 2**31 - 1:
        raise ValueError("种子及最后一局种子须在 0–2147483647 之间")

    maps = load_maps(game.root)
    map_ids = [m["id"] for m in maps]
    map_names = {m["id"]: m["name"] for m in maps}
    if map_id != "all" and map_id not in map_names:
        raise ValueError(f"无效的地图 ID: {map_id}")

    slots = lineup["slots"]
    team_names = lineup["team_names"]
    team_members = [[slots[t * 4 + s]["label"] for s in range(4)] for t in range(3)]
    totals = [
        {"name": team_names[t], "members": team_members[t], "score": 0, "wins": 0,
         "kills": 0, "steals": 0, "progress_sum": 0.0, "avg_progress": 0.0}
        for t in range(3)
    ]

    output = ROOT / "output" / uuid.uuid4().hex
    output.mkdir(parents=True)

    def state(status: str, completed: int) -> dict:
        rows = []
        for row in totals:
            avg_p = round(row["progress_sum"] / completed, 1) if completed else 0.0
            rows.append({
                "name": row["name"], "members": row["members"], "score": row["score"],
                "wins": row["wins"], "kills": row["kills"], "steals": row["steals"],
                "avg_progress": avg_p,
            })
        return {
            "status": status, "mode": "team_escort", "game": game.id, "game_title": game.title,
            "games": games, "completed": completed, "totals": rows, "output": output.name,
        }

    progress(state("running", 0))
    cache = ROOT / "output" / "cache" / game.id
    referee = build_referee(game.root, cache)

    built_workers: dict[str, Path] = {}
    workers_by_pid: dict[int, Path] = {}
    styles = ["starter"] * 12
    for spec in slots:
        pid = spec["seat"]
        if spec["kind"] == "builtin":
            styles[pid] = spec["style"]
        else:
            key = str(spec["folder"].resolve())
            if key not in built_workers:
                built_workers[key] = build_seat_worker(spec["folder"], game.root, cache)
            workers_by_pid[pid] = built_workers[key]

    rank_points = game.rules.get("scoring", {}).get("rank_points", [30, 15, 0])
    seats_meta = _replay_seats(slots)
    matches = []

    for i in range(games):
        cur_map = map_ids[i % len(map_ids)] if map_id == "all" else map_id
        spawn_seats = PERMS_6[i % len(PERMS_6)]
        cur_seed = seed + i
        replay_file = output / f"{i + 1:04}.json"
        res = asyncio.run(
            _run_one_async(referee, workers_by_pid, styles, team_names, cur_map, spawn_seats, cur_seed, replay_file, game.root)
        )
        _attach_replay_seats(replay_file, seats_meta, team_names)

        places = res.get("places") or [1, 2, 3]
        progress_vals = res.get("progress") or [0.0, 0.0, 0.0]
        team_kills = [0, 0, 0]
        team_steals = [0, 0, 0]
        for st in res.get("player_stats") or []:
            t = int(st.get("team", 0))
            if 0 <= t < 3:
                team_kills[t] += int(st.get("kills", 0))
                team_steals[t] += int(st.get("steals", 0))

        match_scores = []
        for t in range(3):
            place = max(1, min(3, int(places[t])))
            pts = int(rank_points[place - 1])
            match_scores.append(pts)
            totals[t]["score"] += pts
            totals[t]["wins"] += int(place == 1)
            totals[t]["kills"] += team_kills[t]
            totals[t]["steals"] += team_steals[t]
            totals[t]["progress_sum"] += float(progress_vals[t])

        winner_idx = int(res.get("winner", 0))
        winner_name = team_names[winner_idx] if 0 <= winner_idx < 3 else ""
        match = {
            "number": i + 1,
            "seed": cur_seed,
            "map": cur_map,
            "map_name": map_names.get(cur_map, cur_map),
            "winner": winner_name,
            "progress": [round(float(p), 1) for p in progress_vals],
            "ranks": places,
            "scores": match_scores,
            "kills": team_kills,
            "replay": f"/escort-replay/viewer.html?replay=/output/{output.name}/{replay_file.name}",
        }
        matches.append(match)
        on_match(match)
        progress(state("running", i + 1))

    final = state("done", games)
    (output / "summary.json").write_text(
        json.dumps({**final, "matches": matches}, ensure_ascii=False, indent=2),
        encoding="utf-8",
    )
    progress(final)
    return final
