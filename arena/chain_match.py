"""Local Chain Arena matches. Only run trusted programs; this is not a sandbox."""
from __future__ import annotations

import asyncio
from contextlib import AsyncExitStack, asynccontextmanager
import json
from pathlib import Path
import uuid

from arena import ROOT, native_match

PRACTICE = [
    {'id': 'brawler', 'name': '近战陪练', 'version': 'brawler'},
    {'id': 'anchor', 'name': '重心陪练', 'version': 'anchor'},
    {'id': 'whipmaster', 'name': '锁链大师', 'version': 'whipmaster'},
    {'id': 'starter', 'name': '起手陪练', 'version': 'starter'},
]
PROTO = 'aae-step-1'
MAX_LINE = 65536
MAX_OUTPUT = 8 * 1024 * 1024


def maps(root: Path):
    return json.loads((root / 'game/maps.json').read_text(encoding='utf-8'))['maps']


def map_options(root):
    return [{'id': m['id'], 'name': m['name']} for m in maps(root)]


def schedule(root, map_id):
    available = maps(root)
    if map_id == 'all':
        return available
    selected = [m for m in available if m['id'] == map_id]
    if not selected:
        raise ValueError('请选择有效的地图')
    return selected


def prepare(root, bots):
    native = root / 'native'
    cache = ROOT / 'output/cache/chain'

    def build(folder, filename):
        return str(native_match.build_program(folder, cache, include=native / 'include', entry=filename))

    referee = build(native, 'referee.cpp')
    commands = []
    for name, program in bots:
        try:
            if isinstance(program, str):
                commands.append([build(native, 'bot_sparring.cpp'), '--style', program])
            else:
                commands.append([build(program, 'bot.cpp')])
        except native_match.CompileError as exc:
            raise native_match.CompileError(f'{name} 编译失败\n{exc}') from exc
    return referee, commands


@asynccontextmanager
async def process(command, limit=MAX_LINE):
    proc = await asyncio.create_subprocess_exec(
        *command, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.DEVNULL, limit=limit)
    try:
        yield proc
    finally:
        if proc.returncode is None:
            try:
                proc.kill()
            except ProcessLookupError:
                pass
        await proc.communicate()


def send(proc, packet):
    proc.stdin.write(json.dumps(packet, separators=(',', ':'), allow_nan=False).encode() + b'\n')


async def exchange(proc, packet):
    send(proc, packet)
    await proc.stdin.drain()
    return await proc.stdout.readline()


class Seat:
    def __init__(self, process, index):
        self.proc = process
        self.index = index
        self.fault = None
        self.used = 0

    async def request(self, packet):
        if self.fault:
            return {}
        turn = packet.get('turn', -1)
        try:
            line = await asyncio.wait_for(exchange(self.proc, packet), 5 if turn <= 0 else 2)
            self.used += len(line)
            if not line or not line.endswith(b'\n'):
                raise ValueError('进程提前退出')
            if len(line) > MAX_LINE or self.used > MAX_OUTPUT:
                raise ValueError('输出超限')
            reply = json.loads(line)
            if not isinstance(reply, dict) or reply.get('proto') != PROTO:
                raise ValueError('协议标记有误')
            if turn < 0:
                if reply.get('t') != 'ready':
                    raise ValueError('未就绪')
                return {}
            if (reply.get('t') != 'act' or reply.get('turn') != turn
                    or not isinstance(reply.get('act'), dict)):
                raise ValueError('动作格式或回合号有误')
            # Only pass the seven numeric controls to the local referee.
            action = {}
            for key in ('move_x', 'move_y', 'stance', 'whip_x', 'whip_y', 'whip_power', 'reel_power'):
                val = reply['act'].get(key, 0)
                if type(val) not in (int, float) or not -1e100 < val < 1e100:
                    raise ValueError('动作参数有误')
                action[key] = val
            return action
        except (ValueError, RecursionError, OSError, asyncio.TimeoutError) as err:
            reason = '响应超时' if isinstance(err, asyncio.TimeoutError) else '程序退出或输出无效'
            if isinstance(err, ValueError) and str(err) in ('输出超限', '未就绪', '动作格式或回合号有误', '动作参数有误', '协议标记有误'):
                reason = str(err)
            self.fault = {'seat': self.index, 'turn': turn, 'reason': reason}
            if self.proc.returncode is None:
                try:
                    self.proc.kill()
                except ProcessLookupError:
                    pass
            return {}


async def round_trip(referee, packet):
    line = await asyncio.wait_for(exchange(referee, packet), timeout=10)
    if not line:
        raise RuntimeError('链球裁判意外退出')
    return json.loads(line)


async def run_match(setup, names, base, field, seed):
    ref_exe, commands = setup
    arena = {**base['arena'], **field['arena']}
    arena['pillar_count'] = len(arena['pillars'])
    rules = {**base, 'arena': arena}
    seats = [dict(seat=i, team=i, label=name) for i, name in enumerate(names)]
    budgets = dict(firstCpuMs=rules['match']['first_cpu_ms'], stepCpuMs=rules['match']['step_cpu_ms'],
                   stepWallMs=2000, maxLineBytes=MAX_LINE, maxTotalBytes=MAX_OUTPUT)
    meta = dict(proto=PROTO, seed=seed, seats=seats, map=field['id'], theme=field['theme'],
                mapName=field['name'], rules=rules,
                obstacleKinds={k: [item.get('kind', '') for item in arena[k]] for k in ('pillars', 'walls')})
    init = dict(t='init', rules=rules, seed=seed)
    async with AsyncExitStack() as stack:
        referee = await stack.enter_async_context(process([ref_exe], limit=2**20))
        clients = [Seat(await stack.enter_async_context(process(cmd)), i) for i, cmd in enumerate(commands)]
        state = await round_trip(referee, {**init, 'seats': seats})
        await asyncio.gather(*(s.request(dict(**init, proto=PROTO, seat=s.index, team=s.index,
                                              seatCount=len(seats), budgets=budgets)) for s in clients))
        frames = [state['frame']]
        events = state['events']
        actions = []
        for turn in range(rules['match']['max_ticks']):
            obs = state['obsBySeat']
            replies = await asyncio.gather(*(s.request(dict(t='obs', proto=PROTO, turn=turn,
                                                            obs=obs[str(s.index)])) for s in clients))
            state = await round_trip(referee, dict(t='step', actions=dict(enumerate(replies))))
            frames.append(state['frame'])
            events.extend(state['events'])
            actions.append({'turn': turn, 'seats': {k: {'effectiveAction': v}
                            for k, v in state['effectiveActions'].items()}})
            if state['done']:
                break
        else:
            raise RuntimeError('裁判在回合上限后未返回结果')
        for s in clients:
            if not s.fault:
                try:
                    send(s.proc, dict(t='end', proto=PROTO, reason='finished', turn=len(actions)))
                    await s.proc.stdin.drain()
                except OSError:
                    pass
        # Give programs a short opportunity to consume the end packet.
        await asyncio.wait([asyncio.create_task(s.proc.wait()) for s in clients], timeout=.1)
        result = {**state['result'], 'faults': [s.fault for s in clients if s.fault], 'turns': len(actions)}
    return dict(schema='aae.replay/1', META=meta, FRAM=frames, EVNT=events, ACTN=actions, RSLT=result)


async def play(bots, count, seed, progress, on_match, game, map_id):
    fields = schedule(game.root, map_id)
    names = [name for name, _ in bots]
    totals = [dict(name=name, score=0, wins=0, kills=0, faults=0) for name in names]
    matches = []
    out = ROOT / 'output' / uuid.uuid4().hex

    def snapshot(status):
        return dict(status=status, game=game.id, mode=game.mode, game_title=game.title,
                    games=count, completed=len(matches), output=out.name, totals=[dict(t) for t in totals])

    progress(snapshot('running'))
    setup = prepare(game.root, bots)
    out.mkdir(parents=True)
    for i in range(count):
        field = fields[i % len(fields)]
        doc = await run_match(setup, names, game.rules, field, seed+i)
        result = doc['RSLT']
        scores = [round(result['scores'][str(k)]*100, 4) for k in range(len(names))]
        kills = [p['kills'] for p in doc['FRAM'][-1]['players']]
        winner = result['winner']
        for k, row in enumerate(totals):
            row['score'] = round(row['score'] + scores[k], 4)
            row['wins'] += winner == k
            row['kills'] += kills[k]
        for fault in result['faults']:
            totals[fault['seat']]['faults'] += 1
        path = out / f'{i+1:04}.json'
        path.write_text(json.dumps(doc, ensure_ascii=False, separators=(',', ':')), encoding='utf-8')
        match = dict(number=i+1, seed=seed+i, map=field['id'], map_name=field['name'],
                     winner=names[winner] if winner is not None else '平局', scores=scores, kills=kills,
                     ranks=[result['ranks'].index(k)+1 for k in range(len(names))],
                     faults=result['faults'], replay=f'/chain-replay/viewer.html?replay=/output/{out.name}/{path.name}')
        matches.append(match)
        on_match(match)
        progress(snapshot('running'))
    final = snapshot('done')
    (out/'summary.json').write_text(json.dumps({**final, 'matches': matches}, ensure_ascii=False, indent=2),
                                    encoding='utf-8')
    progress(final)
    return final
