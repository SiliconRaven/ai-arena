"""Run local matches with the public roster and retain their replays."""
from __future__ import annotations

import argparse
import asyncio
from dataclasses import dataclass
from functools import cached_property
from importlib import import_module
import json
from pathlib import Path
import uuid

from arena import GAMES_DIR, ROOT, chain_match, escort_match, mech_match, native_match, replay

CHARACTER_NAMES = {
    'astra': 'GPT Astra', 'claude': 'Claude', 'deepseek': 'DeepSeek', 'doubao': '豆包',
    'fable': 'Claude Fable', 'gemini': 'Gemini', 'glm': 'GLM', 'grok': 'Grok', 'hy': '混元 HY',
    'kimi': 'Kimi', 'qwen': '千问', 'sol': 'GPT Sol', 'sonnet': 'Claude Sonnet', 'terra': 'GPT Terra',
}


@dataclass(frozen=True)
class Game:
    id: str
    title: str
    include_bot: bool
    limit_workers: bool = False
    mode: str = 'ffa'

    @property
    def root(self):
        return GAMES_DIR / f'ai-{self.id}'

    @property
    def practice_root(self):
        return self.root / 'workspace/practice'

    @cached_property
    def rules(self):
        return json.loads(self.rule_path.read_text(encoding='utf-8'))

    @property
    def rule_path(self):
        return self.root / ('game/rules.json' if self.mode == 'dungeon' else 'rules.json')

    @property
    def entry_file(self):
        return 'squad.json' if self.mode == 'dungeon' else 'bot.cpp'

    @cached_property
    def characters(self):
        if self.mode in ('team_escort', 'team_mech', 'chain', 'dungeon'):
            return {}
        return {key: CHARACTER_NAMES.get(key, key) for key in replay.character_ids(self.root / 'assets')}

    def competitors(self):
        return json.loads((self.root / 'entrants/roster.json').read_text(encoding='utf-8'))

    def extras(self):
        """Side-episode contestants: selectable by ID, never part of the default pool."""
        path = self.root / 'entrants-extra/roster.json'
        return json.loads(path.read_text(encoding='utf-8')) if path.is_file() else []

    def practice(self):
        if self.mode == 'chain':
            return list(chain_match.PRACTICE)
        if self.mode == 'team_escort':
            return list(escort_match.BUILTIN_STYLES)
        return json.loads((self.practice_root / 'roster.json').read_text(encoding='utf-8'))

    def roster(self):
        return self.competitors() + self.practice()

    def player_limits(self):
        if self.mode == 'chain':
            return self.rules['match']['min_teams'], self.rules['match']['max_teams']
        return self.rules['min_players'], self.rules['max_players']

    def options(self):
        competitors, practice = self.competitors(), self.practice()
        default_bot = (self.root / 'workspace/my-bot').relative_to(ROOT).as_posix()
        if self.mode == 'team_escort':
            has_entrants = len(competitors) > 0
            default_teams = (
                [['astra', 'sol', 'stepfun', 'glm'],
                 ['neon', 'carbon', 'kimi', 'deepseek'],
                 ['fable', 'opus', 'qwen', 'minimax']]
                if has_entrants else
                [['self', 'tier2_mid', 'tier2_mid', 'tier2_mid'],
                 ['tier3_strong', 'tier3_strong', 'tier3_strong', 'tier3_strong'],
                 ['tier4_master', 'tier4_master', 'tier4_master', 'tier4_master']]
            )
            default_names = ['GPT 队', 'Gemini 队', 'Claude 队'] if has_entrants else ['我的战队', '3档猎人队', '4档大师队']
            return {
                'id': self.id, 'title': self.title, 'mode': self.mode, 'default_bot': default_bot,
                'competitors': competitors, 'practice': practice,
                'maps': escort_match.load_maps(self.root),
                'default_teams': default_teams, 'default_team_names': default_names,
            }
        minimum, maximum = self.player_limits()
        maps = chain_match.map_options(self.root) if self.mode == 'chain' else []
        if self.mode == 'team_mech':
            maps = mech_match.map_options(self.root)
        return {'id': self.id, 'title': self.title, 'mode': self.mode, 'default_bot': default_bot,
                'include_bot': self.include_bot or not competitors, 'roster': competitors + practice + self.extras(),
                'characters': self.characters,
                'maps': maps,
                'kill_points': self.rules['scoring']['kill_weight_c']*100 if self.mode == 'chain' else None,
                'practice_ids': [row['id'] for row in practice],
                'min': minimum, 'max': maximum}


KNOCKBACK = Game('knockback', '擂台乱斗', include_bot=True)
SMASH = Game('smash', 'AI Smash · 平台混战', include_bot=False, limit_workers=True)
ESCORT = Game('escort', 'AI Escort · 4v4v4 滑步弓', include_bot=False, mode='team_escort')
CHAIN = Game('chain', 'AI 链球大战 · 锁链大乱斗', include_bot=False, mode='chain')
DUNGEON = Game('dungeon', '机器人小队 · 首期三兵种', include_bot=False, mode='dungeon')
MECH = Game('mech', '机甲大战 · 双机联赛', include_bot=False, mode='team_mech')
GAMES = {game.id: game for game in (KNOCKBACK, SMASH, ESCORT, CHAIN, DUNGEON, MECH) if game.rule_path.is_file()}
DEFAULT_GAME = next(iter(GAMES.values()))
RULES = DEFAULT_GAME.rules


def roster():
    return DEFAULT_GAME.roster()


def select(bot, ids, *, game=DEFAULT_GAME):
    if not isinstance(ids, (list, tuple)) or any(not isinstance(key, str) for key in ids):
        raise ValueError('对手名单格式不正确')
    bots = []
    if bot is not None:
        folder = Path(bot).expanduser().resolve()
        if folder == ROOT / 'my-bot' and not folder.exists():
            folder = game.root / 'workspace/my-bot'
        if not (folder / game.entry_file).is_file():
            raise ValueError(f'你的程序文件夹中必须有 {game.entry_file}')
        bots.append(('你', folder))
    if len(ids) != len(set(ids)):
        raise ValueError('不能重复选择同一个对手')
    minimum, maximum = (n - len(bots) for n in game.player_limits())
    if not minimum <= len(ids) <= maximum:
        count = str(minimum) if minimum == maximum else f'{minimum}–{maximum}'
        raise ValueError(f'请选择 {count} 位内置选手')
    entries = {entry['id']: (entry['name'], game.root / 'entrants' / entry['id'])
               for entry in game.competitors()}
    entries.update({entry['id']: (entry['name'], game.root / 'entrants-extra' / entry['id'])
                    for entry in game.extras()})
    entries.update({entry['id']: (entry['name'], entry['id'] if game.mode == 'chain' else game.practice_root / entry['id'])
                    for entry in game.practice()})
    if any(key not in entries for key in ids):
        raise ValueError('对手不在名单中，请刷新页面')
    for key in ids:
        name, path = entries[key]
        if not isinstance(path, str) and not (path / game.entry_file).is_file():
            raise ValueError(f"找不到 {name} 的 {game.entry_file}")
        bots.append((name, path))
    if len({name for name, _ in bots}) != len(bots):
        raise ValueError('参赛名称必须互不相同')
    return bots


def play(bots, games, seed, progress=lambda _: None, on_match=lambda _: None, *, game=DEFAULT_GAME, character=None, map_id='all'):
    if type(games) is not int or not 1 <= games <= 100000:
        raise ValueError('场数必须是 1–100000 的整数')
    if type(seed) is not int or seed < 0 or seed + games - 1 > 2**31 - 1:
        raise ValueError('种子及最后一局种子须在 0–2147483647 之间')
    if game.mode == 'chain':
        return asyncio.run(chain_match.play(bots, games, seed, progress, on_match, game, map_id))
    if game.mode == 'team_mech':
        return mech_match.play(bots, games, seed, progress, on_match, game, map_id)
    output = ROOT / 'output' / uuid.uuid4().hex
    output.mkdir(parents=True)
    totals = [{'name': name, 'score': 0, 'wins': 0, 'kills': 0} for name, _ in bots]
    matches = []
    def state(status, completed):
        return {'status': status, 'game': game.id, 'game_title': game.title, 'games': games, 'completed': completed,
                'totals': [dict(total) for total in totals], 'output': output.name}

    progress(state('running', 0))
    cache = ROOT / 'output/cache' / game.id
    if game.mode == 'dungeon':
        runner = import_module('games.ai-dungeon.runner')
        template = (game.root / 'replay/index.html').read_text(encoding='utf-8')
        if template.count('__REPLAY_DATA__') != 1:
            raise ValueError('机器人小队回放模板不完整')
    else:
        prepared = native_match.prepare(bots, game.rules, cache,
                                        native=game.root / 'native', limit_workers=game.limit_workers)
    for i in range(games):
        if game.mode == 'dungeon':
            result = runner.run(bots, seed + i)
            # The original scoring distinguishes credited eliminations and their point values.
            kills = [0] * len(bots)
            for frame in result['frames']:
                for event in frame['events']:
                    if event['type'] == 'kill' and event.get('player') in range(len(bots)):
                        kills[event['player']] += 1
        else:
            result = native_match.run_prepared(prepared, seed + i, game.rules)
            kills = result['result']['kills']
        if character is not None:
            result.setdefault('presentation', {})['characters'] = {bots[0][0]: character}
        values = result['result']
        for seat, total in enumerate(totals):
            total['score'] += values['score'][seat]
            total['kills'] += kills[seat]
            total['wins'] += values['rank'][seat] == 1
        filename = f'{i + 1:04}.html'
        payload = json.dumps(result, ensure_ascii=False, separators=(',', ':'))
        html = (template.replace('__REPLAY_DATA__', payload.replace('<', r'\u003c'))
                if game.mode == 'dungeon' else replay.render_html(result, root=game.root))
        (output / filename).write_text(html, encoding='utf-8')
        (output / f'{i + 1:04}.json').write_text(payload, encoding='utf-8')
        match = {'number': i + 1, 'seed': seed + i, 'replay': f'/output/{output.name}/{filename}',
                 'ranks': values['rank'], 'scores': values['score'], 'kills': kills}
        matches.append(match)
        on_match(match)
        progress(state('running', i + 1))
    final = state('done', games)
    (output / 'summary.json').write_text(json.dumps({**final, 'matches': matches}, ensure_ascii=False, indent=2),
                                         encoding='utf-8')
    progress(final)
    return final


def _parse_escort_team(spec: str) -> list[str]:
    parts = [part.strip() for part in spec.split(',') if part.strip()]
    if len(parts) == 1:
        return parts * 4
    if len(parts) != 4:
        raise ValueError(f'每支队伍需要 1 个（自动填满 4 席）或 4 个逗号分隔的席位 ID，收到：{spec}')
    return parts


def main():
    parser = argparse.ArgumentParser(description='运行本地对战')
    parser.add_argument('--game', choices=GAMES, default=DEFAULT_GAME.id, help='游戏 ID')
    parser.add_argument('--bot', help='你的程序文件夹。机器人小队使用 Python，其他游戏使用 C++')
    parser.add_argument('--opponents', nargs='+', help='所选游戏的内置选手 ID（推车护送请用 --team 参数）')
    parser.add_argument('--team0', help='AI Escort 队伍 1 席位（1 个或逗号分隔 4 个，如 self,tier2_mid,tier2_mid,tier2_mid）')
    parser.add_argument('--team1', help='AI Escort 队伍 2 席位（1 个或逗号分隔 4 个，如 tier3_strong 或 neon,carbon,kimi,deepseek）')
    parser.add_argument('--team2', help='AI Escort 队伍 3 席位（1 个或逗号分隔 4 个，如 tier4_master）')
    parser.add_argument('--names', help='AI Escort 三支队伍名（逗号分隔，可选）')
    parser.add_argument('--map', default='all', help='推车护送或链球大战的地图 ID，all 轮换全部地图')
    parser.add_argument('--games', type=int, default=2)
    parser.add_argument('--seed', type=int, default=1)
    args = parser.parse_args()
    try:
        game = GAMES[args.game]
        if game.mode == 'team_escort':
            opts = game.options()
            defaults = opts['default_teams']
            teams = [
                _parse_escort_team(args.team0) if args.team0 else defaults[0],
                _parse_escort_team(args.team1) if args.team1 else defaults[1],
                _parse_escort_team(args.team2) if args.team2 else defaults[2],
            ]
            team_names = [n.strip() for n in args.names.split(',')] if args.names else None
            lineup = escort_match.resolve_lineup(game, teams, bot_folder=args.bot, team_names=team_names)
            result = escort_match.play(
                lineup, args.games, args.seed,
                lambda state: print(f"\r已完成 {state['completed']}/{state['games']}", end='', flush=True),
                game=game, map_id=args.map,
            )
        else:
            if not args.opponents:
                parser.error('--opponents is required for this game')
            bots = select(args.bot, args.opponents, game=game)
            result = play(bots, args.games, args.seed,
                          lambda state: print(f"\r已完成 {state['completed']}/{state['games']}", end='', flush=True),
                          game=game, map_id=args.map)
        print('\n' + json.dumps(result, ensure_ascii=False, indent=2))
    except (ValueError, OSError, native_match.CompileError, RuntimeError) as exc:
        parser.exit(1, f'\n出错：{exc}\n')


if __name__ == '__main__':
    main()
