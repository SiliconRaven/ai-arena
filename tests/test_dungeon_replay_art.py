"""Check Robot Squad's offline HTML, separate JSON and practice-only package."""
import base64
from importlib import import_module
import json
from pathlib import Path
import re
import struct
import tempfile
import unittest
from unittest.mock import patch

from arena import dungeon_replay, package, public_match, tournament

GAME = public_match.DUNGEON


def captain_art(html):
    start = re.search(r'const CAPTAIN_ART\s*=\s*', html).end()
    return json.JSONDecoder().raw_decode(html, start)[0]


class DungeonReplayArtTest(unittest.TestCase):
    def test_public_and_tournament_replays(self):
        bots = public_match.select(None, ['argon', 'opus', 'baseline'], game=GAME)
        # A custom team can borrow the name of an unselected competitor.
        bots.append(('GPT-6 Astra', GAME.root / 'workspace/baseline'))
        names = [name for name, _ in bots]
        result = {'header': {'names': names}, 'frames': [{'events': []}],
                  'result': {'score': [0] * 4, 'rank': [1] * 4},
                  'note': '</script>/*CAPTAIN_ART*/null __REPLAY_DATA__'}
        seats = {str(i): {'name': name, 'path': str(path)} for i, (name, path) in enumerate(bots)}
        match = {'index': 1, 'map': None, 'seats': list(seats), 'seed': 42}
        runner = import_module('games.ai-dungeon.runner')
        with tempfile.TemporaryDirectory() as tmp, patch.object(public_match, 'ROOT', Path(tmp)), \
                patch.object(runner, 'run', return_value=result):
            final = public_match.play(bots, 1, 42, game=GAME)
            tournament._run_dungeon_worker((match, seats, tmp, True))
            single = Path(tmp) / 'output' / final['output'] / '0001'
            batch = Path(tmp) / '00001'
            html = single.with_suffix('.html').read_text(encoding='utf-8')
            self.assertEqual(html, batch.with_suffix('.html').read_text(encoding='utf-8'))
            for path in (single, batch):
                self.assertEqual(json.loads(path.with_suffix('.json').read_bytes()), result)
            embedded = html.split('id="replay-data">', 1)[1].split('</script>', 1)[0]
            self.assertEqual(json.loads(embedded), result)
            art = captain_art(html)
            self.assertEqual(set(art), set(names[:2]))
            for name, key in zip(names, ('gemini', 'claude')):
                for pose, file in [('idle', f'{key}.png'), ('stride', f'{key}/stride.png')]:
                    self.assertEqual(base64.b64decode(art[name][pose], validate=True),
                                     (GAME.root / 'assets/figures' / file).read_bytes())

    def test_public_sheets(self):
        bots = public_match.select(None, [row['id'] for row in GAME.competitors()], game=GAME)
        art = captain_art(dungeon_replay.prepare(GAME, bots)('{}'))
        self.assertEqual(set(art), {name for name, _ in bots})
        for images in art.values():
            for pose, expected in [('idle', (128, 128)), ('stride', (1536, 192))]:
                data = base64.b64decode(images[pose], validate=True)
                self.assertEqual(struct.unpack_from('>II', data, 16), expected)

    def test_missing_sheet_and_unlisted_id(self):
        rows = [{'id': 'astra', 'name': 'A'}, {'id': '../other', 'name': 'B'}]
        bots = [(row['name'], GAME.root / 'entrants' / row['id']) for row in rows]
        with patch.object(public_match.Game, 'competitors', return_value=rows), \
                patch.object(dungeon_replay, '_png', side_effect=['idle', None]):
            self.assertEqual(captain_art(dungeon_replay.prepare(GAME, bots)('{}')), {})

    def test_player_package(self):
        files = package.contents(GAME)
        self.assertIn('arena/dungeon_replay.py', files)
        self.assertIn('games/ai-dungeon/assets/CREDITS.md', files)
        self.assertIn('games/ai-dungeon/workspace/practice/baseline/unit.py', files)
        self.assertIn(b'/*CAPTAIN_ART*/null ?? {}', files['games/ai-dungeon/replay/index.html'])
        self.assertEqual({key: value for key, value in files.items() if '/entrants/' in key},
                         {'games/ai-dungeon/entrants/roster.json': b'[]\n'})
        self.assertFalse(any('/assets/figures/' in key for key in files))
