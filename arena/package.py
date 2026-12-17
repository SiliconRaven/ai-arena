"""Build a standalone local player package from the public repository."""
from __future__ import annotations

import argparse
import io
import os
from pathlib import Path
import tempfile
import zipfile

from arena import ROOT, public_match, replay

SHARED_FILES = (
    "LICENSE", "start.cmd", "server.py", "index.html",
    "arena/__init__.py", "arena/native_match.py", "arena/escort_match.py", "arena/chain_match.py",
    "arena/public_match.py", "arena/replay.py", "arena/package.py", "arena/mech_match.py",
    "arena/tournament.py", "arena/team_hub.py", "arena/dungeon_replay.py",
)
GAME_FILES = (
    "workspace/RULES.md", "prompts/PROMPT.md", "PLAYER_PACKAGE.md", "rules.json",
    "native/step_referee.cpp", "native/step_supervisor.cpp", "native/step_boot.cpp",
    "workspace/practice/roster.json",
)
ESCORT_GAME_FILES = (
    "workspace/RULES.md", "workspace/bench.cpp", "prompts/PROMPT.md",
    "prompts/EP1_ORIGINAL_CAPTAIN.md", "prompts/EP1_ORIGINAL_MEMBER.md",
    "PLAYER_PACKAGE.md", "rules.json", "game/rules.json", "game/maps.json",
    "native/seat_referee.cpp", "native/seat_worker.cpp", "assets/CREDITS.md",
)
CHAIN_GAME_FILES = (
    "workspace/RULES.md", "workspace/baseline/bot.cpp", "prompts/PROMPT.md", "PLAYER_PACKAGE.md",
    "rules.json", "game/maps.json", "native/referee.cpp", "native/bot_sparring.cpp",
    "native/include/engine.hpp", "native/include/json.hpp", "assets/CREDITS.md",
    "replay/viewer.html", "replay/replay.css", "replay/replay.js", "replay/three/LICENSE",
    "replay/three/three.module.min.js", "replay/three/three.core.min.js", "replay/three/OrbitControls.js",
)
PROGRAM_SUFFIXES = {".cpp", ".h", ".hpp", ".hh", ".inc"}


def contents(game=public_match.DEFAULT_GAME, *, with_entrants=False) -> dict[str, bytes]:
    if with_entrants and game.mode != "chain":
        raise ValueError("The audience package is supported for Chain Arena only")
    prefix = game.root.relative_to(ROOT).as_posix()
    files = {name: (ROOT / name).read_bytes() for name in SHARED_FILES}
    if (game.root / 'workspace.zip').is_file():
        files[f"{prefix}/workspace.zip"] = (game.root / 'workspace.zip').read_bytes()
    if game.mode in ("dungeon", "team_mech"):
        names = ["workspace/RULES.md", "workspace/practice/roster.json", "prompts/PROMPT.md",
                 "PLAYER_PACKAGE.md", "replay/index.html"]
        if game.mode == "dungeon":
            names.extend(["game/rules.json", "loader.py", "runner.py", "assets/CREDITS.md",
                          *(f"game/{name}.py" for name in ("__init__", "engine", "mapgen", "sight", "zone"))])
        else:
            names.extend(["rules.json", "replay/native-panels.css", "replay/native3d.js", "replay/replay.js",
                          "replay/assets/CREDITS.txt", "replay/assets/mech/mech_parts.glb", "replay/assets/mech/skins.json",
                          "replay/vendor/BufferGeometryUtils.js", "replay/vendor/GLTFLoader.js", "replay/vendor/LICENSE"])
            names.extend(p.relative_to(game.root).as_posix() for p in (game.root / "native").rglob("*")
                         if p.suffix in PROGRAM_SUFFIXES)
            for name in CHAIN_GAME_FILES:
                if name.startswith("replay/three/"):
                    files["games/ai-chain/" + name] = (public_match.CHAIN.root / name).read_bytes()
        for folder in [game.root / "workspace/baseline", *(game.practice_root / row["id"] for row in game.practice())]:
            for path in folder.rglob("*"):
                if path.suffix in PROGRAM_SUFFIXES or path.suffix == ".py" or path.name in ("squad.json", "loadout.json"):
                    names.append(path.relative_to(game.root).as_posix())
        for name in names:
            source = game.root / name
            if source.resolve() != source:
                raise ValueError("Unexpected symbolic link in the player package")
            files[f"{prefix}/{name}"] = source.read_bytes()
            if name.startswith("workspace/baseline/"):
                files[f"{prefix}/workspace/my-bot/{name.removeprefix('workspace/baseline/')}"] = source.read_bytes()
        if game.mode == "dungeon":
            # The practice-only viewer has no local portraits when opening a dropped JSON.
            viewer = f"{prefix}/replay/index.html"
            files[viewer] = files[viewer].replace(b"/*CAPTAIN_ART*/null;", b"/*CAPTAIN_ART*/null ?? {};")
        files["README.md"] = files[f"{prefix}/PLAYER_PACKAGE.md"]
        files[f"{prefix}/entrants/roster.json"] = b"[]\n"
        return files
    if game.mode == "chain":
        files.update({f"{prefix}/{name}": (game.root / name).read_bytes() for name in CHAIN_GAME_FILES})
        files["README.md"] = files[f"{prefix}/PLAYER_PACKAGE.md"]
        files[f"{prefix}/entrants/roster.json"] = b"[]\n"
        files[f"{prefix}/workspace/my-bot/bot.cpp"] = files[f"{prefix}/workspace/baseline/bot.cpp"]
        if with_entrants:
            # Only the listed entry points are public. Never walk player directories.
            entries = game.competitors()
            if not entries:
                raise ValueError("Run from the full repository to include the public roster")
            for folder, rows in (("entrants", entries), ("entrants-extra", game.extras())):
                for entry in rows:
                    key = entry["id"]
                    if not key.isascii() or not key.replace("-", "").isalnum():
                        raise ValueError("Invalid Chain Arena contestant ID")
                    path = game.root / folder / key / "bot.cpp"
                    if path.resolve() != path:
                        raise ValueError("Contestant sources cannot be symlinks")
                    files[f"{prefix}/{folder}/{key}/bot.cpp"] = path.read_bytes()
                files[f"{prefix}/{folder}/roster.json"] = (game.root / folder / "roster.json").read_bytes()
            files[f"{prefix}/README.md"] = (game.root / "README.md").read_bytes()
            files["README.md"] = (game.root / "AUDIENCE.md").read_bytes()
            files[f"{prefix}/AUDIENCE.md"] = files["README.md"]
        return files
    if game.mode == "team_escort":
        files.update({f"{prefix}/{name}": (game.root / name).read_bytes() for name in ESCORT_GAME_FILES})
        files["README.md"] = files[f"{prefix}/PLAYER_PACKAGE.md"]
        files[f"{prefix}/entrants/roster.json"] = b"[]\n"
        for folder in (game.root / "native/include", game.root / "native/bots", game.root / "replay"):
            for path in sorted(folder.rglob("*")):
                if path.is_file() and path.suffix in {".hpp", ".html", ".css", ".js", ".json", ".md"}:
                    files[path.relative_to(ROOT).as_posix()] = path.read_bytes()
        baseline = game.root / "workspace/baseline"
        for source in sorted(baseline.rglob("*")):
            if source.is_file() and source.suffix in PROGRAM_SUFFIXES:
                name = source.relative_to(ROOT).as_posix()
                files[name] = source.read_bytes()
                files[f"{prefix}/workspace/my-bot/{source.relative_to(baseline).as_posix()}"] = files[name]
        return files
    files.update({f"{prefix}/{name}": (game.root / name).read_bytes() for name in GAME_FILES})
    files["README.md"] = files[f"{prefix}/PLAYER_PACKAGE.md"]
    files[f"{prefix}/entrants/roster.json"] = b"[]\n"
    assets = game.root / "assets"
    for path in [*(game.root / "native/include").glob("*.hpp"),
                 *(game.root / "replay").glob("*"),
                 *assets.glob("stage/*.png"), *assets.glob("fx/*.png"), *assets.glob("CREDITS.md")]:
        if path.is_file() and path.suffix in {".hpp", ".html", ".css", ".js", ".png", ".md"}:
            files[path.relative_to(ROOT).as_posix()] = path.read_bytes()
    for character in game.characters:
        for path in replay.character_files(assets, character):
            files[path.relative_to(ROOT).as_posix()] = path.read_bytes()
    baseline = game.root / "workspace/baseline"
    folders = [baseline, *(game.practice_root / row["id"] for row in game.practice())]
    for folder in folders:
        for source in sorted(folder.rglob("*")):
            if source.is_file() and source.suffix in PROGRAM_SUFFIXES:
                name = source.relative_to(ROOT).as_posix()
                files[name] = source.read_bytes()
                if folder == baseline:
                    files[f"{prefix}/workspace/my-bot/{source.relative_to(baseline).as_posix()}"] = files[name]
    return files


def bundle(game=public_match.DEFAULT_GAME, *, with_entrants=False) -> bytes:
    output = io.BytesIO()
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
        prefix = "ai-arena-chain/" if with_entrants else "ai-arena-player/"
        for name, data in sorted(contents(game, with_entrants=with_entrants).items()):
            entry = zipfile.ZipInfo(prefix + name, (2026, 1, 1, 0, 0, 0))
            entry.compress_type = zipfile.ZIP_DEFLATED
            entry.external_attr = 0o100644 << 16
            archive.writestr(entry, data)
    return output.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", choices=public_match.GAMES, default=public_match.DEFAULT_GAME.id)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--with-entrants", action="store_true", help="Include the public Chain Arena roster")
    args = parser.parse_args()
    name = "player-package.zip" if args.game == "knockback" else f"{args.game}-player-package.zip"
    if args.with_entrants:
        if args.game != "chain":
            parser.error("--with-entrants requires --game chain")
        name = "chain-audience.zip"
    out = args.out or ROOT / "output" / name
    data = bundle(public_match.GAMES[args.game], with_entrants=args.with_entrants)
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=out.parent, suffix=".zip", delete=False) as stream:
        temporary = Path(stream.name)
        stream.write(data)
    try:
        os.replace(temporary, out)
    finally:
        temporary.unlink(missing_ok=True)
    print(f"Package: {out.resolve()}")


if __name__ == "__main__":
    main()
