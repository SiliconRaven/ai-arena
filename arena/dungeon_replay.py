"""Prepare a standalone Robot Squad viewer once per lineup."""
from __future__ import annotations

import base64
import json
from pathlib import Path

_FIGURES = {
    'astra': 'astra', 'sol': 'sol', 'argon': 'gemini', 'opus': 'claude',
    'kimi': 'kimi', 'deepseek': 'deepseek', 'qwen': 'qwen', 'glm': 'glm', 'minimax': 'minimax',
}
_DATA = '__REPLAY_DATA__'
_ART = '/*CAPTAIN_ART*/null'


def _png(path: Path) -> str | None:
    try:
        if path.resolve() != path or not path.is_file():
            return None
        data = path.read_bytes()
    except (OSError, RuntimeError):
        return None
    if data.startswith(b'\x89PNG\r\n\x1a\n'):
        return base64.b64encode(data).decode('ascii')
    return None


def prepare(game, bots):
    template = (game.root / 'replay/index.html').read_text(encoding='utf-8')
    if template.count(_DATA) != 1 or template.count(_ART) != 1:
        raise ValueError('机器人小队回放模板不完整')
    figures = game.root / 'assets/figures'
    art = {}
    for row in game.competitors():
        figure = _FIGURES.get(row['id'])
        # A custom tournament bot can have the same display name as a public entrant.
        if not figure or (row['name'], game.root / 'entrants' / row['id']) not in bots:
            continue
        idle = _png(figures / f'{figure}.png')
        stride = _png(figures / figure / 'stride.png')
        if idle and stride:
            art[row['name']] = {'idle': idle, 'stride': stride}

    encoded = json.dumps(art, separators=(',', ':')).replace('<', r'\u003c')
    # Split the original template so placeholder-like names in either JSON stay literal.
    parts = [part.replace(_ART, encoded) for part in template.split(_DATA)]

    def render_html(payload: str) -> str:
        return payload.replace('<', r'\u003c').join(parts)

    return render_html
