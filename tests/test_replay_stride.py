"""Verify that the offline viewers and player packages share the optional stride assets."""
import base64
import json
import shutil
import tempfile
import unittest
from pathlib import Path

from arena import ROOT, package, public_match, replay


class StrideFilesTest(unittest.TestCase):
    def test_portable_html(self):
        for game in (public_match.KNOCKBACK, public_match.SMASH):
            with self.subTest(game=game.id), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                shutil.copytree(game.root / "replay", root / "replay")
                (root / "entrants").mkdir()
                (root / "entrants/roster.json").write_text("[]")
                for name in ("astra", "gemini", "doubao"):
                    for folder in ("figures", "avatars"):
                        path = root / "assets" / folder / f"{name}.png"
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_bytes(b"stand")
                    poses = root / "assets/figures" / name
                    poses.mkdir()
                    for pose in ("walk_a", "walk_b", "hurt"):
                        (poses / f"{pose}_map_192.png").write_bytes(pose.encode())
                    if name != "gemini":
                        (poses / "stride.png").write_bytes(name.encode())
                data = {"header": {"names": ["A", "B"]}, "frames": [],
                        "presentation": {"characters": {"A": "astra", "B": "gemini"}}}
                page = replay.render_html(data, root=root)
                images = json.JSONDecoder().raw_decode(page.split("const MATCH_ART = ", 1)[1])[0]["images"]
                self.assertEqual({key for key in images if key.endswith("/stride.png")}, {"figures/astra/stride.png"})
                self.assertEqual(base64.b64decode(images["figures/astra/stride.png"]), b"astra")
                self.assertIn("figures/gemini.png", images)
                self.assertIn("figures/gemini/hurt_map_192.png", images)
                self.assertFalse(any(key.endswith(("/walk_a_map_192.png", "/walk_b_map_192.png")) for key in images))
                self.assertNotIn("<script src=", page)
                output = root / "match.html"
                output.write_text(page, encoding="utf-8")
                self.assertEqual(replay.read_replay(output), data)

    def test_package_includes_every_available_sheet(self):
        for game in (public_match.KNOCKBACK, public_match.SMASH):
            with self.subTest(game=game.id):
                files = package.contents(game)
                self.assertFalse(any(key.endswith(("/walk_a_map_192.png", "/walk_b_map_192.png")) for key in files))
                sheets = {path.relative_to(ROOT).as_posix(): path.read_bytes()
                          for path in game.root.glob("assets/figures/*/stride.png")}
                self.assertEqual({key: value for key, value in files.items() if key.endswith("/stride.png")}, sheets)
