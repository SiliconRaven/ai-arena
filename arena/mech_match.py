"""Play AI Mech with the frozen native referee and trusted local C++ programs."""
from __future__ import annotations

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from types import SimpleNamespace
import uuid

from arena import ROOT, native_match

GAME_ROOT = ROOT / 'games/ai-mech'
BUILD_CACHE = ROOT / 'output/cache/mech'
SEED_MAX = 2**31 - 1
MAP_NAMES = {
    'cross': '十字路口', 'pillars': '石柱阵', 'corridor': '双廊', 'diamond': '菱形广场',
    'gates': '闸门', 'islands': '孤岛', 'corners': '四角工厂', 'ring': '圆环',
    'lanes': '平行车道', 'bunker': '堡垒', 'open': '旷野', 'grid': '网格',
}
FLAGS = (*native_match.COMPILER_FLAGS, '-static') if os.name == 'nt' else native_match.COMPILER_FLAGS


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def map_options(root):
    return [{'id': row['name'], 'name': MAP_NAMES[row['name']]} for row in read(root / 'rules.json')['stage']['maps']]


def schedule(root, map_id, seed, count):
    ids = [row['id'] for row in map_options(root)]
    if type(seed) is not int or type(count) is not int or not 1 <= count <= 100000 or not 0 <= seed <= SEED_MAX:
        raise ValueError('场数须为 1–100000，种子须为 0–2147483647')
    if map_id == 'all':
        start, step = seed, 1
    elif map_id in ids:
        step = len(ids)
        start = seed // step * step + ids.index(map_id)
        if start > SEED_MAX:
            start -= step
    else:
        raise ValueError('请选择有效的地图')
    stop = start + step * count
    if stop - step > SEED_MAX:
        raise ValueError('最后一局种子超出范围')
    return range(start, stop, step)


def loadouts(bots, rules):
    if len(bots) != 4:
        raise ValueError('机甲大战需要四个席位，1/2 号为青方，3/4 号为橙方')
    costs, result = [], []
    for label, folder in bots:
        try:
            raw = read(folder / 'loadout.json')
            kit = {slot: raw[slot] for slot in rules['default_loadout']}
            pieces = [rules['parts'][slot][name] for slot, name in kit.items()]
        except (OSError, KeyError, TypeError, ValueError):
            raise ValueError(f'{label} 的 loadout.json 缺少有效零件') from None
        if any(part.get('retired') and not rules.get('allow_retired_parts') or
               part.get('experimental') and not rules.get('allow_experimental_parts') for part in pieces):
            raise ValueError(f'{label} 的配装包含当前规则不可用的零件')
        if sum(part['mass'] for part in pieces) > rules['parts']['chassis'][kit['chassis']]['load_limit']:
            raise ValueError(f'{label} 重量超过底盘上限')
        if sum(part['draw'] for part in pieces) > rules['parts']['generator'][kit['generator']]['output']:
            raise ValueError(f'{label} 功耗超过发电机输出')
        costs.append(sum(part['cost'] for part in pieces))
        result.append(kit)
    for team in (0, 1):
        total = sum(costs[team*2:team*2+2])
        if total > rules['team_budget']:
            raise ValueError(f'{("青方", "橙方")[team]}超出队伍预算（{total}/{rules["team_budget"]}）')
    return result


def compile_sources(folder, sources, name, extra=()):
    compiler = native_match.compiler()
    fingerprint = sha256(json.dumps([compiler, FLAGS, extra, sources]).encode())
    paths = sorted(path for path in folder.rglob('*') if path.is_file() and path.suffix in {'.cpp', '.h', '.hpp', '.inc'})
    for path in paths:
        fingerprint.update(path.relative_to(folder).as_posix().encode() + b'\0' + sha256(path.read_bytes()).digest())
    out = BUILD_CACHE / fingerprint.hexdigest()
    target = out / (name + native_match.EXE)
    if target.is_file():
        return target
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='build-', dir=out) as local:
        work = Path(local)
        partial = work / target.name
        cwd = folder
        if os.name == 'nt' and not str(folder).isascii():
            cwd = work / 'source'
            for path in paths:
                staged = cwd / path.relative_to(folder)
                staged.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(path, staged)
        compiled = subprocess.run(
            [compiler, *FLAGS, *sources, *extra, '-o', str(partial)], cwd=cwd,
            capture_output=True, encoding='utf-8', errors='replace', timeout=300,
        )
        if compiled.returncode:
            raise native_match.CompileError((compiled.stdout + compiled.stderr)[-16000:])
        native_match.install(partial, target)
    return target


def prepare(root, bots, rules):
    bots = [(name, Path(folder).resolve()) for name, folder in bots]
    parts = loadouts(bots, rules)
    trusted = {}
    for tool in ('step_referee', 'step_supervisor', 'step_boot'):
        flags = ('-pthread',) if tool != 'step_boot' else ()
        if os.name == 'nt':
            flags += ('-lshell32',)
        trusted[tool] = str(compile_sources(root / 'native', [tool + '.cpp'], tool, flags))
    supervisor = trusted['step_supervisor']
    limits = ['--worker-limits', native_match.windows_worker_limits(rules)] if os.name == 'nt' else []
    commands = []
    for index, (name, folder) in enumerate(bots):
        if not (folder / 'bot.cpp').is_file():
            raise ValueError(f'找不到 {name} 的 bot.cpp')
        try:
            binary = compile_sources(folder, sorted(p.name for p in folder.glob('*.cpp')), 'bot')
        except native_match.CompileError as error:
            raise native_match.CompileError(f'{name} 编译失败\n{error}', seat=index) from error
        commands.append([supervisor, *limits, '--trusted-local-gated', trusted['step_boot'], '--trusted-local', str(binary)])
    return trusted['step_referee'], {
        'supervisor': supervisor, 'commands': commands, 'names': [name for name, _ in bots],
        'rules': rules, 'loadouts': parts,
    }


def played(replay):
    result = replay['result']
    return (
        result['winner_team'],
        result['kills'],
        result['score'],
        result['rank'],
        [{'seat': i, 'turn': entry['turn'], 'reason': entry['problem'].split(':', 1)[0]}
         for i, faults in enumerate(result['faults']) for entry in faults],
    )


def run_match(setup, seed, paints, mech_names):
    referee, inputs = setup
    run = subprocess.run(
        [referee, '--experimental-supervised'], input=json.dumps({**inputs, 'seed': seed}, allow_nan=False) + '\n',
        capture_output=True, encoding='utf-8', errors='replace', timeout=600,
    )
    if run.returncode:
        raise RuntimeError('机甲裁判中止：' + run.stderr[-2000:])
    record = json.loads(run.stdout)
    document = {key: record[key] for key in ('header', 'frames', 'result')}
    document['header']['mech_names'] = mech_names
    document['header']['skinKeys'] = paints
    result = document['result']
    result['faults'] = [
        [{'turn': event['turn'], 'problem': event['problem'].split(':', 1)[0]} for event in faults]
        for faults in result['faults']
    ]
    return document


def play(bots, count, seed, progress, on_match, game, map_id='all'):
    seeds = schedule(game.root, map_id, seed, count)
    output = ROOT / 'output' / uuid.uuid4().hex
    names = [name for name, _ in bots]
    totals = [dict(name=name, score=0, wins=0, kills=0, faults=0) for name in names]
    matches = []

    def snapshot(status):
        return dict(status=status, game=game.id, mode=game.mode, game_title=game.title, games=count,
                    completed=len(matches), output=output.name, totals=[dict(row) for row in totals])

    progress(snapshot('running'))
    roster = {row['id']: row for row in read(game.root / 'entrants/roster.json')}
    profiles = [roster.get(Path(folder).name, {}) if Path(folder).resolve().parent == game.root / 'entrants' else {} for _, folder in bots]
    paints = [row.get('skin') for row in profiles]
    mech_names = [row.get('mechName', '') for row in profiles]
    setup = prepare(game.root, bots, game.rules)
    output.mkdir(parents=True)
    for number, match_seed in enumerate(seeds, start=1):
        replay = run_match(setup, match_seed, paints, mech_names)
        winner, kills, scores, ranks, faults = played(replay)
        stage = replay['header']['stage']['map']
        for i, row in enumerate(totals):
            row['score'] += scores[i]
            row['wins'] += winner == i//2
            row['kills'] += kills[i]
            row['faults'] += len(replay['result']['faults'][i])
        filename = f'{number:04}.json'
        (output / filename).write_text(json.dumps(replay, ensure_ascii=False, separators=(',', ':')), encoding='utf-8')
        result = dict(number=number, seed=match_seed, map=stage, map_name=MAP_NAMES[stage],
                      winner='平局' if winner is None else ('青方', '橙方')[winner], winner_team=winner,
                      scores=scores, kills=kills, ranks=ranks, faults=faults,
                      replay=f'/mech-replay/index.html?src=/output/{output.name}/{filename}')
        matches.append(result)
        on_match(result)
        progress(snapshot('running'))
    final = snapshot('done')
    (output / 'summary.json').write_text(json.dumps({**final, 'matches': matches}, ensure_ascii=False, indent=2), encoding='utf-8')
    progress(final)
    return final


def select(provided, root):
    practice = root / 'workspace/practice'
    entrants = root / 'entrants'
    roster = {row['id']: (row['name'], folder / row['id'])
              for folder in (entrants, practice) for row in read(folder / 'roster.json')}
    bots = []
    for key in provided:
        if '=' in key:
            name, folder = key.split('=', 1)
            if not name or not folder:
                raise ValueError('程序填写方式为 名称=文件夹')
            bots.append((name, Path(folder)))
        elif key in roster:
            bots.append(roster[key])
        else:
            raise ValueError(f'未知机甲选手：{key}')
    return bots


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bots', nargs=4, default=['astra-team2', 'deepseek-team2', 'baseline', 'anchor'])
    parser.add_argument('--seed', type=int, default=42)
    parser.add_argument('--games', type=int, default=1)
    parser.add_argument('--map', default='all')
    args = parser.parse_args(argv)
    game = SimpleNamespace(id='mech', mode='team_mech', title='AI 机甲大战', root=GAME_ROOT, rules=read(GAME_ROOT / 'rules.json'))
    try:
        final = play(select(args.bots, game.root), args.games, args.seed, lambda _: None,
                     lambda result: print(f"{result['number']:04} {result['map_name']} · {result['winner']} · {result['replay']}"),
                     game, args.map)
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f'{error}\n')
    print(ROOT / 'output' / final['output'] / 'summary.json')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
