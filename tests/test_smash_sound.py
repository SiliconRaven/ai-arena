"""The practice package and the standalone viewer must carry the same sound bank."""
import unittest

from arena import package, public_match, replay


class SmashSoundTest(unittest.TestCase):
    def test_portable_html(self):
        game = public_match.SMASH
        files = package.contents(game)
        page = replay.render_html({"header": {"names": ["A"]}, "frames": []}, root=game.root)
        self.assertIn('id="sound"', page)
        self.assertNotIn("<script src=", page)
        for name in ("samples.js", "sound.js"):
            script = files[f"games/ai-smash/replay/{name}"].decode("utf-8")
            self.assertTrue(script.strip() and script in page, f"{name} must be inlined")
