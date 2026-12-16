"""Run multi-combination parallel batch tournaments across all six AI Arena games.

Examples:
    python -m arena.tournament --game knockback --games 1000 --workers 4
    python -m arena.tournament --game smash --bot path/to/submission --rounds 1 --workers 4
    python -m arena.tournament --game chain --bot path/to/submission --focus --games 500 --workers 4
    python -m arena.tournament --game chain --entrants extra2 --rounds 1 --workers 4
    python -m arena.tournament --game dungeon --entrants all+practice --players 2,4,6,8,10 --games 5000 --workers 4
    python -m arena.tournament --game mech --bracket team2 --games 672 --workers 4
    python -m arena.tournament --game escort --bot path/to/workspace --games 360 --workers 4
"""
from __future__ import annotations

import argparse
import asyncio
from collections import Counter, defaultdict
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor, as_completed
import datetime
from importlib import import_module
import itertools
import json
import math
import os
from pathlib import Path
import random
import sys
import tempfile
import threading
import time

from arena import ROOT, chain_match, escort_match, mech_match, native_match, public_match, replay

MAX_ENUMERATE_COMBOS = 50_000
SEED_MAX = 2**31 - 1

ESCORT_PRESET_TEAMS = {
    'ep1': [
        ('gpt', 'GPT 队', ['astra', 'sol', 'stepfun', 'glm']),
        ('gemini', 'Gemini 队', ['neon', 'carbon', 'kimi', 'deepseek']),
        ('claude', 'Claude 队', ['fable', 'opus', 'qwen', 'minimax']),
    ],
    'practice': [
        ('tier2_team', '2档正规队', ['tier2_mid', 'tier2_mid', 'tier2_mid', 'tier2_mid']),
        ('tier3_team', '3档猎人队', ['tier3_strong', 'tier3_strong', 'tier3_strong', 'tier3_strong']),
        ('tier4_team', '4档大师队', ['tier4_master', 'tier4_master', 'tier4_master', 'tier4_master']),
    ],
}


def _now_iso() -> str:
    return datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds')


def _fmt_duration(seconds: float) -> str:
    seconds = max(0, int(round(seconds)))
    h, rem = divmod(seconds, 3600)
    m, s = divmod(rem, 60)
    if h:
        return f'{h}h{m:02d}m{s:02d}s'
    if m:
        return f'{m}m{s:02d}s'
    return f'{s}s'


def _parse_bot_spec(raw: str, index: int, entry_file: str) -> tuple[str, str, Path]:
    if '=' in raw:
        label, path_str = raw.split('=', 1)
        label = label.strip()
        path_str = path_str.strip()
        if not label or not path_str:
            raise ValueError(f'--bot 格式应为 路径 或 名称=路径，收到：{raw}')
    else:
        path_str = raw.strip()
        label = f'我的程序' if index == 0 else f'我的程序-{index + 1}'
    folder = Path(path_str).expanduser().resolve()
    if not (folder / entry_file).is_file():
        raise ValueError(f'程序目录缺少 {entry_file}：{folder}')
    eid = f'custom:{index + 1}' if '=' not in raw else f'custom:{label}'
    return eid, label, folder


def _parse_player_counts(raw: str | None, game, pool_size: int) -> list[int]:
    lo, hi = game.player_limits()
    if raw:
        counts = []
        for token in raw.split(','):
            token = token.strip()
            if not token:
                continue
            try:
                val = int(token)
            except ValueError as exc:
                raise ValueError(f'--players 必须是整数或逗号分隔整数，收到：{raw}') from exc
            if not lo <= val <= hi:
                raise ValueError(f'{game.title} 每局人数须在 {lo}–{hi} 之间，收到：{val}')
            if val > pool_size:
                raise ValueError(f'参赛池只有 {pool_size} 位选手，无法安排 {val} 人局')
            if val not in counts:
                counts.append(val)
        if not counts:
            raise ValueError('--players 不能为空')
        return counts
    if lo == hi:
        if pool_size < lo:
            raise ValueError(f'{game.title} 需要至少 {lo} 位选手，当前只有 {pool_size} 位')
        return [lo]
    default_k = min(pool_size, max(lo, min(hi, 4)))
    if pool_size < lo:
        raise ValueError(f'{game.title} 至少需要 {lo} 位选手，当前只有 {pool_size} 位')
    return [default_k]


def _resolve_ffa_pool(game, entrant_specs: list[str] | None, bot_specs: list[str] | None) -> tuple[list[dict], set[str]]:
    comp_by_id = {row['id']: row for row in game.competitors()}
    extra_by_id = {row['id']: row for row in game.extras()}
    prac_by_id = {row['id']: row for row in game.practice()}

    selected_ids: list[str] = []
    if not entrant_specs:
        selected_ids = [row['id'] for row in game.competitors()]
        if not selected_ids:
            selected_ids = [row['id'] for row in game.practice()]
    else:
        for token in entrant_specs:
            if token == 'all':
                selected_ids.extend(row['id'] for row in game.competitors())
            elif token == 'practice':
                selected_ids.extend(row['id'] for row in game.practice())
            elif token == 'all+practice':
                selected_ids.extend(row['id'] for row in game.competitors())
                selected_ids.extend(row['id'] for row in game.practice())
            elif token in ('extra1', 'extra2'):
                # A rerun shares its half with the first attempt, so it joins only by ID.
                half = [eid for eid, row in extra_by_id.items() if row['half'] == token and not row.get('rerun')]
                if not half:
                    raise ValueError(f'{game.title} 没有番外选手')
                selected_ids.extend(half)
            elif token == 'none':
                pass
            else:
                selected_ids.append(token)

    pool: list[dict] = []
    seen_ids: set[str] = set()
    seen_names: set[str] = set()

    for eid in selected_ids:
        if eid in seen_ids:
            continue
        if eid in comp_by_id or eid in extra_by_id:
            row = comp_by_id.get(eid) or extra_by_id[eid]
            folder = (game.root / ('entrants' if eid in comp_by_id else 'entrants-extra') / eid).resolve()
            if not (folder / game.entry_file).is_file():
                raise ValueError(f'找不到内置选手 {eid} 的 {game.entry_file}')
            pool.append({'id': eid, 'name': row['name'], 'kind': 'folder', 'path': str(folder), 'custom': False})
            seen_ids.add(eid)
            seen_names.add(row['name'])
        elif eid in prac_by_id:
            row = prac_by_id[eid]
            if game.mode == 'chain':
                pool.append({'id': eid, 'name': row['name'], 'kind': 'style', 'style': eid, 'custom': False})
            else:
                folder = (game.practice_root / eid).resolve()
                if not (folder / game.entry_file).is_file():
                    raise ValueError(f'找不到陪练 {eid} 的 {game.entry_file}')
                pool.append({'id': eid, 'name': row['name'], 'kind': 'folder', 'path': str(folder), 'custom': False})
            seen_ids.add(eid)
            seen_names.add(row['name'])
        else:
            raise ValueError(f'未知选手或陪练 ID：{eid}')

    custom_ids: set[str] = set()
    for idx, raw in enumerate(bot_specs or []):
        eid, label, folder = _parse_bot_spec(raw, idx, game.entry_file)
        base_id, base_label = eid, label
        suffix = 2
        while eid in seen_ids or label in seen_names:
            eid = f'{base_id}-{suffix}'
            label = f'{base_label} ({suffix})'
            suffix += 1
        pool.append({'id': eid, 'name': label, 'kind': 'folder', 'path': str(folder), 'custom': True})
        seen_ids.add(eid)
        seen_names.add(label)
        custom_ids.add(eid)

    return pool, custom_ids


def _balanced_subset(combos: list[tuple[str, ...]], quota: int, rng: random.Random) -> list[tuple[str, ...]]:
    """Select `quota` unique combinations balancing entrant appearances and pairwise coverage."""
    if quota <= 0:
        return []
    if quota >= len(combos):
        out = list(combos)
        rng.shuffle(out)
        return out
    indices = list(range(len(combos)))
    rng.shuffle(indices)
    chosen: list[tuple[str, ...]] = []
    appear = Counter()
    pairs = Counter()
    remaining = indices
    # For large candidate pools, evaluate a bounded random window each step for speed.
    window = 256
    for _ in range(quota):
        sample_size = min(len(remaining), window)
        best_pos = 0
        best_key = None
        for pos in range(sample_size):
            combo = combos[remaining[pos]]
            app_max = max(appear[e] for e in combo)
            app_sum = sum(appear[e] for e in combo)
            pair_sum = sum(pairs[(a, b)] for a, b in itertools.combinations(combo, 2))
            key = (app_max, app_sum, pair_sum)
            if best_key is None or key < best_key:
                best_key = key
                best_pos = pos
                if key == (0, 0, 0):
                    break
        picked_idx = remaining.pop(best_pos)
        combo = combos[picked_idx]
        chosen.append(combo)
        for e in combo:
            appear[e] += 1
        for a, b in itertools.combinations(combo, 2):
            pairs[(a, b)] += 1
    return chosen


def _balanced_sample_large(ids: list[str], k: int, quota: int, rng: random.Random,
                           focus_ids: set[str] | None = None) -> list[tuple[str, ...]]:
    """Construct `quota` balanced k-subsets when C(N, k) is too large to enumerate."""
    appear = Counter({e: 0 for e in ids})
    pairs = Counter()
    chosen: list[tuple[str, ...]] = []
    focus_list = [e for e in ids if focus_ids and e in focus_ids]

    for _ in range(quota):
        picked: list[str] = []
        if focus_list:
            rng.shuffle(focus_list)
            first = min(focus_list, key=lambda e: appear[e])
            picked.append(first)
        while len(picked) < k:
            candidates = [e for e in ids if e not in picked]
            rng.shuffle(candidates)
            nxt = min(
                candidates,
                key=lambda e: (
                    appear[e],
                    sum(pairs[(min(e, p), max(e, p))] for p in picked),
                ),
            )
            picked.append(nxt)
        combo = tuple(sorted(picked))
        chosen.append(combo)
        for e in combo:
            appear[e] += 1
        for a, b in itertools.combinations(combo, 2):
            pairs[(a, b)] += 1
    return chosen


def _schedule_ffa(game, pool: list[dict], custom_ids: set[str], counts: list[int],
                  rounds: int | None, total_games: int | None, seed: int,
                  map_id: str, focus: bool) -> dict:
    rng = random.Random(seed)
    ids = [row['id'] for row in pool]
    focus_set = custom_ids if (focus and custom_ids) else None
    if focus and not custom_ids:
        raise ValueError('使用 --focus 时需要至少指定一个 --bot')

    fields = chain_match.schedule(game.root, map_id) if game.mode == 'chain' else []
    map_ids = [f['id'] for f in fields] if fields else ['default']

    # Determine per-k quotas if --games is specified.
    quotas: dict[int, int] = {}
    if total_games is not None:
        base, rem = divmod(total_games, len(counts))
        for idx, k in enumerate(counts):
            quotas[k] = base + (1 if idx < rem else 0)
    else:
        rounds = rounds if rounds is not None else 1

    per_k_matches: list[list[tuple[str, ...]]] = []
    combo_totals: dict[str, int] = {}

    for k in counts:
        total_c = math.comb(len(ids), k)
        if focus_set:
            non_focus = len(ids) - len(focus_set)
            total_c -= math.comb(non_focus, k) if non_focus >= k else 0
        combo_totals[str(k)] = total_c
        if total_c <= 0:
            raise ValueError(f'无法在 {len(ids)} 位选手中生成 {k} 人组合')

        if total_c <= MAX_ENUMERATE_COMBOS:
            all_combos = [
                c for c in itertools.combinations(ids, k)
                if not focus_set or any(e in focus_set for e in c)
            ]
            if total_games is None:
                selected: list[tuple[str, ...]] = []
                for _ in range(rounds):
                    batch = list(all_combos)
                    rng.shuffle(batch)
                    selected.extend(batch)
            else:
                q = quotas[k]
                full_cycles, rem = divmod(q, len(all_combos))
                selected = []
                for _ in range(full_cycles):
                    batch = list(all_combos)
                    rng.shuffle(batch)
                    selected.extend(batch)
                if rem:
                    selected.extend(_balanced_subset(all_combos, rem, rng))
        else:
            if total_games is None:
                raise ValueError(
                    f'{len(ids)} 选 {k} 共有 {total_c:,} 种组合，超过穷举上限 {MAX_ENUMERATE_COMBOS:,}。'
                    f'请改用 --games 10000 指定总局数，或加 --focus 只跑包含自己程序的组合。'
                )
            selected = _balanced_sample_large(ids, k, quotas[k], rng, focus_set)
        per_k_matches.append(selected)

    # Interleave different player counts so partial progress reflects all sizes.
    interleaved: list[tuple[str, ...]] = []
    max_len = max((len(lst) for lst in per_k_matches), default=0)
    for i in range(max_len):
        for lst in per_k_matches:
            if i < len(lst):
                interleaved.append(lst[i])

    matches = []
    for idx, combo in enumerate(interleaved):
        seats = list(combo)
        rng.shuffle(seats)
        m_seed = seed + idx
        if m_seed > SEED_MAX:
            raise ValueError('种子超出范围（0–2147483647）')
        matches.append({
            'index': idx + 1,
            'seed': m_seed,
            'map': map_ids[idx % len(map_ids)],
            'seats': seats,
        })

    return {
        'format': 'ai-arena-tournament-1',
        'created': _now_iso(),
        'game': game.id,
        'mode': game.mode,
        'seed': seed,
        'map': map_id,
        'players': counts,
        'combo_totals': combo_totals,
        'entrants': pool,
        'matches': matches,
    }


def _resolve_mech_seat(spec: str, game, roster_by_id: dict[str, dict], practice_by_id: dict[str, dict]) -> dict:
    spec = spec.strip()
    if spec in roster_by_id:
        row = roster_by_id[spec]
        return {'id': spec, 'name': row['name'], 'path': str((game.root / 'entrants' / spec).resolve()),
                'skin': row.get('skin'), 'mechName': row.get('mechName', '')}
    if spec in practice_by_id:
        row = practice_by_id[spec]
        return {'id': spec, 'name': row['name'], 'path': str((game.practice_root / spec).resolve()),
                'skin': None, 'mechName': ''}
    folder = Path(spec).expanduser().resolve()
    if not (folder / 'bot.cpp').is_file() or not (folder / 'loadout.json').is_file():
        raise ValueError(f'机甲席位必须是内置 ID 或同时包含 bot.cpp 与 loadout.json 的目录：{spec}')
    return {'id': str(folder), 'name': folder.name, 'path': str(folder), 'skin': None, 'mechName': ''}


def _resolve_mech_teams(game, bracket: str, team_specs: list[str] | None,
                        bot_specs: list[str] | None, ally: str) -> tuple[list[dict], set[str]]:
    competitors = game.competitors()
    practice = game.practice()
    roster_by_id = {row['id']: row for row in competitors}
    practice_by_id = {row['id']: row for row in practice}

    teams: list[dict] = []
    seen_ids: set[str] = set()
    custom_ids: set[str] = set()

    if bracket in ('team1', 'team2', 'solo'):
        grouped: dict[str, list[dict]] = defaultdict(list)
        for row in competitors:
            if row.get('round') == bracket:
                grouped[row['team']].append(row)
        for team_key, rows in grouped.items():
            rows.sort(key=lambda r: r.get('seat', 0))
            if len(rows) != 2:
                continue
            if bracket == 'solo':
                label = f"{rows[0]['short']}（单人双机）"
                tid = f"{rows[0]['id'].removesuffix('-solo1')}-solo"
            else:
                label = f"{rows[0]['short']} + {rows[1]['short']}"
                tid = f"{team_key}-{bracket}"
            seats = [
                _resolve_mech_seat(r['id'], game, roster_by_id, practice_by_id)
                for r in rows
            ]
            teams.append({'id': tid, 'name': label, 'seats': seats, 'custom': False})
            seen_ids.add(tid)
    elif bracket == 'practice':
        for tid, label, pair in [
            ('prac-base-anchor', '基准 + 重卫', ('baseline', 'anchor')),
            ('prac-rush-orbit', '突袭 + 环猎', ('rush', 'orbit')),
            ('prac-base-orbit', '基准 + 环猎', ('baseline', 'orbit')),
            ('prac-rush-anchor', '突袭 + 重卫', ('rush', 'anchor')),
        ]:
            seats = [_resolve_mech_seat(s, game, roster_by_id, practice_by_id) for s in pair]
            teams.append({'id': tid, 'name': label, 'seats': seats, 'custom': False})
            seen_ids.add(tid)
    elif bracket != 'none':
        raise ValueError(f'机甲大战 --bracket 须为 team2 / team1 / solo / practice / none，收到：{bracket}')

    for idx, raw in enumerate(bot_specs or []):
        eid, label, folder = _parse_bot_spec(raw, idx, 'bot.cpp')
        if not (folder / 'loadout.json').is_file():
            raise ValueError(f'机甲程序目录缺少 loadout.json：{folder}')
        ally_seat = _resolve_mech_seat(ally, game, roster_by_id, practice_by_id)
        tname = f'{label} + {ally_seat["name"]}'
        tid = f'custom-bot-{idx + 1}'
        while tid in seen_ids:
            tid += '_'
        seat0 = {'id': eid, 'name': label, 'path': str(folder), 'skin': None, 'mechName': ''}
        teams.append({'id': tid, 'name': tname, 'seats': [seat0, ally_seat], 'custom': True})
        seen_ids.add(tid)
        custom_ids.add(tid)

    for idx, raw in enumerate(team_specs or []):
        if '=' in raw:
            tname, body = raw.split('=', 1)
            tname = tname.strip()
        else:
            tname, body = f'自定义队-{idx + 1}', raw
        parts = [p.strip() for p in body.split(',') if p.strip()]
        if len(parts) != 2:
            raise ValueError(f'机甲 --team 需要 2 个席位（逗号分隔），收到：{raw}')
        seats = [_resolve_mech_seat(p, game, roster_by_id, practice_by_id) for p in parts]
        tid = f'custom-team-{idx + 1}'
        while tid in seen_ids:
            tid += '_'
        teams.append({'id': tid, 'name': tname, 'seats': seats, 'custom': True})
        seen_ids.add(tid)
        custom_ids.add(tid)

    if len(teams) < 2:
        raise ValueError(f'机甲大战至少需要 2 支队伍，当前只有 {len(teams)} 支')

    # Validate every team's 140-gold budget & parts upfront.
    for team in teams:
        pair_bots = [(s['name'], Path(s['path'])) for s in team['seats']]
        mech_match.loadouts(pair_bots + pair_bots, game.rules)

    return teams, custom_ids


def _schedule_mech(game, teams: list[dict], custom_ids: set[str], rounds: int | None,
                   total_games: int | None, seed: int, map_id: str, focus: bool) -> dict:
    rng = random.Random(seed)
    all_maps = [row['id'] for row in mech_match.map_options(game.root)]
    if map_id == 'all':
        map_indices = list(range(len(all_maps)))
    elif map_id in all_maps:
        map_indices = [all_maps.index(map_id)]
    else:
        raise ValueError(f'无效的机甲地图 ID：{map_id}')

    if focus and not custom_ids:
        raise ValueError('使用 --focus 时需要至少指定一个 --bot 或 --team')

    team_ids = [t['id'] for t in teams]
    pairs = [
        (a, b) for a, b in itertools.combinations(team_ids, 2)
        if not (focus and custom_ids) or (a in custom_ids or b in custom_ids)
    ]
    if not pairs:
        raise ValueError('没有符合条件的对阵组合')

    # Build oriented matchups (both sides: Cyan vs Orange, Orange vs Cyan).
    oriented = [(a, b) for a, b in pairs] + [(b, a) for a, b in pairs]
    step = len(all_maps)  # 12
    base_block = seed // step * step

    selected_pairs: list[tuple[str, str]] = []
    if total_games is None:
        r = rounds if rounds is not None else 1
        for _ in range(r):
            batch = list(oriented)
            rng.shuffle(batch)
            selected_pairs.extend(batch)
    else:
        full_cycles, rem = divmod(total_games, len(oriented))
        for _ in range(full_cycles):
            batch = list(oriented)
            rng.shuffle(batch)
            selected_pairs.extend(batch)
        if rem:
            batch = list(oriented)
            rng.shuffle(batch)
            selected_pairs.extend(batch[:rem])

    # Assign unique seeds whose `seed % 12` matches the target map index.
    next_slot_for_map = {m_idx: 0 for m_idx in map_indices}
    matches = []
    for idx, (blue_id, orange_id) in enumerate(selected_pairs):
        m_idx = map_indices[idx % len(map_indices)]
        slot = next_slot_for_map[m_idx]
        next_slot_for_map[m_idx] = slot + 1
        m_seed = base_block + slot * step + m_idx
        if m_seed < seed:
            slot += 1
            next_slot_for_map[m_idx] = slot + 1
            m_seed = base_block + slot * step + m_idx
        if m_seed > SEED_MAX:
            raise ValueError('种子超出范围（0–2147483647）')
        matches.append({
            'index': idx + 1,
            'seed': m_seed,
            'map': all_maps[m_idx],
            'teams': [blue_id, orange_id],
        })

    return {
        'format': 'ai-arena-tournament-1',
        'created': _now_iso(),
        'game': game.id,
        'mode': game.mode,
        'seed': seed,
        'map': map_id,
        'combo_totals': {'pairs': len(pairs), 'oriented': len(oriented)},
        'teams': teams,
        'matches': matches,
    }


def _resolve_escort_seat(spec: str, game, entrants_by_id: dict[str, dict], default_bot: Path | None) -> dict:
    spec = spec.strip()
    if spec in ('self', 'my-bot'):
        folder = default_bot or (game.root / 'workspace/my-bot').resolve()
        if not (folder / 'bot.cpp').is_file():
            raise ValueError(f'缺少 bot.cpp：{folder}')
        return {'kind': 'code', 'id': 'self', 'label': '我的程序', 'path': str(folder),
                'character': 'player', 'entrant': 'local:my-bot'}
    if spec in escort_match.BUILTIN_BY_ID:
        info = escort_match.BUILTIN_BY_ID[spec]
        return {'kind': 'builtin', 'id': spec, 'style': spec, 'label': info['short'],
                'character': 'sparring', 'entrant': f'bot:{spec}'}
    if spec in entrants_by_id:
        row = entrants_by_id[spec]
        folder = (game.root / 'entrants' / spec).resolve()
        if not (folder / 'bot.cpp').is_file():
            raise ValueError(f'找不到选手 {spec} 的 bot.cpp')
        return {'kind': 'code', 'id': spec, 'label': row['name'], 'path': str(folder),
                'character': 'player', 'entrant': f'entrant:{spec}'}
    folder = Path(spec).expanduser().resolve()
    if not (folder / 'bot.cpp').is_file():
        raise ValueError(f'推车护送席位必须是内置 ID 或包含 bot.cpp 的目录：{spec}')
    return {'kind': 'code', 'id': str(folder), 'label': folder.name, 'path': str(folder),
            'character': 'player', 'entrant': f'local:{folder.name}'}


def _resolve_escort_teams(game, bracket: str, team_specs: list[str] | None,
                          bot_specs: list[str] | None, teammates: str | None) -> tuple[list[dict], set[str]]:
    entrants_by_id = {row['id']: row for row in game.competitors()}
    teams: list[dict] = []
    seen_ids: set[str] = set()
    custom_ids: set[str] = set()

    preset_keys: list[str] = []
    if bracket == 'ep1':
        preset_keys = ['ep1'] if entrants_by_id else ['practice']
    elif bracket == 'practice':
        preset_keys = ['practice']
    elif bracket == 'ep1+practice':
        preset_keys = (['ep1'] if entrants_by_id else []) + ['practice']
    elif bracket != 'none':
        raise ValueError(f'推车护送 --bracket 须为 ep1 / practice / ep1+practice / none，收到：{bracket}')

    for key in preset_keys:
        for tid, tname, seat_ids in ESCORT_PRESET_TEAMS[key]:
            seats = [_resolve_escort_seat(s, game, entrants_by_id, None) for s in seat_ids]
            teams.append({'id': tid, 'name': tname, 'seats': seats, 'custom': False})
            seen_ids.add(tid)

    default_bot_path: Path | None = None
    for idx, raw in enumerate(bot_specs or []):
        eid, label, folder = _parse_bot_spec(raw, idx, 'bot.cpp')
        if default_bot_path is None:
            default_bot_path = folder
        if teammates:
            mate = _resolve_escort_seat(teammates, game, entrants_by_id, folder)
            cap = {'kind': 'code', 'id': eid, 'label': label, 'path': str(folder),
                   'character': 'player', 'entrant': f'local:{label}'}
            seats = [cap, dict(mate), dict(mate), dict(mate)]
            tname = f'{label}+3{mate["label"]}'
        else:
            seat = {'kind': 'code', 'id': eid, 'label': label, 'path': str(folder),
                    'character': 'player', 'entrant': f'local:{label}'}
            seats = [dict(seat) for _ in range(4)]
            tname = f'{label}×4'
        tid = f'custom-bot-{idx + 1}'
        while tid in seen_ids:
            tid += '_'
        teams.append({'id': tid, 'name': tname, 'seats': seats, 'custom': True})
        seen_ids.add(tid)
        custom_ids.add(tid)

    for idx, raw in enumerate(team_specs or []):
        if '=' in raw:
            tname, body = raw.split('=', 1)
            tname = tname.strip()
        else:
            tname, body = f'自定义战队-{idx + 1}', raw
        parts = [p.strip() for p in body.split(',') if p.strip()]
        if len(parts) == 1:
            parts = parts * 4
        if len(parts) != 4:
            raise ValueError(f'推车护送 --team 需要 1 个（自动填满 4 席）或 4 个逗号分隔席位，收到：{raw}')
        seats = [_resolve_escort_seat(p, game, entrants_by_id, default_bot_path) for p in parts]
        tid = f'custom-team-{idx + 1}'
        while tid in seen_ids:
            tid += '_'
        teams.append({'id': tid, 'name': tname, 'seats': seats, 'custom': True})
        seen_ids.add(tid)
        custom_ids.add(tid)

    if len(teams) < 3:
        raise ValueError(f'推车护送每局需要 3 支战队，当前只有 {len(teams)} 支')
    return teams, custom_ids


def _schedule_escort(game, teams: list[dict], custom_ids: set[str], rounds: int | None,
                     total_games: int | None, seed: int, map_id: str, focus: bool) -> dict:
    rng = random.Random(seed)
    maps = escort_match.load_maps(game.root)
    map_ids = [m['id'] for m in maps]
    if map_id == 'all':
        selected_maps = map_ids
    elif map_id in map_ids:
        selected_maps = [map_id]
    else:
        raise ValueError(f'无效的推车护送地图 ID：{map_id}')

    if focus and not custom_ids:
        raise ValueError('使用 --focus 时需要至少指定一个 --bot 或 --team')

    team_ids = [t['id'] for t in teams]
    combos = [
        c for c in itertools.combinations(team_ids, 3)
        if not (focus and custom_ids) or any(tid in custom_ids for tid in c)
    ]
    if not combos:
        raise ValueError('没有符合条件的 3 队组合')

    # Each (combo, map, spawn_perm) unit covers balanced spawns & maps.
    units = [
        (combo, mid, perm)
        for combo in combos
        for mid in selected_maps
        for perm in escort_match.PERMS_6
    ]
    selected_units: list[tuple[tuple[str, str, str], str, tuple[int, int, int]]] = []
    if total_games is None:
        r = rounds if rounds is not None else 1
        for _ in range(r):
            batch = list(units)
            rng.shuffle(batch)
            selected_units.extend(batch)
    else:
        full_cycles, rem = divmod(total_games, len(units))
        for _ in range(full_cycles):
            batch = list(units)
            rng.shuffle(batch)
            selected_units.extend(batch)
        if rem:
            batch = list(units)
            rng.shuffle(batch)
            selected_units.extend(batch[:rem])

    matches = []
    for idx, (combo, mid, perm) in enumerate(selected_units):
        m_seed = seed + idx
        if m_seed > SEED_MAX:
            raise ValueError('种子超出范围（0–2147483647）')
        matches.append({
            'index': idx + 1,
            'seed': m_seed,
            'map': mid,
            'spawn_seats': list(perm),
            'teams': list(combo),
        })

    return {
        'format': 'ai-arena-tournament-1',
        'created': _now_iso(),
        'game': game.id,
        'mode': game.mode,
        'seed': seed,
        'map': map_id,
        'combo_totals': {'triplets': len(combos), 'map_spawn_units': len(units)},
        'teams': teams,
        'matches': matches,
    }


def _run_dungeon_worker(args: tuple) -> dict:
    """Top-level picklable worker for ProcessPoolExecutor (Robot Squad)."""
    match, entrants_by_id, replay_dir, save_replay = args
    runner = import_module('games.ai-dungeon.runner')
    t0 = time.monotonic()
    seat_ids = match['seats']
    bots = [(entrants_by_id[eid]['name'], Path(entrants_by_id[eid]['path'])) for eid in seat_ids]
    result = runner.run(bots, match['seed'])
    kills = [0] * len(bots)
    for frame in result['frames']:
        for event in frame['events']:
            if event['type'] == 'kill' and event.get('player') in range(len(bots)):
                kills[event['player']] += 1
    values = result['result']
    faults = [len(f) if isinstance(f, list) else int(bool(f)) for f in values.get('faults', [0] * len(bots))]
    replay_rel = None
    if save_replay and replay_dir:
        out = Path(replay_dir)
        out.mkdir(parents=True, exist_ok=True)
        payload = json.dumps(result, ensure_ascii=False, separators=(',', ':'))
        json_path = out / f"{match['index']:05}.json"
        json_path.write_text(payload, encoding='utf-8')
        tpl = (public_match.DUNGEON.root / 'replay/index.html').read_text(encoding='utf-8')
        html = tpl.replace('__REPLAY_DATA__', payload.replace('<', r'\u003c'))
        html_path = out / f"{match['index']:05}.html"
        html_path.write_text(html, encoding='utf-8')
        replay_rel = f'replays/{html_path.name}'
    return {
        'index': match['index'],
        'status': 'ok',
        'seed': match['seed'],
        'map': match['map'],
        'seats': seat_ids,
        'scores': [round(float(s), 4) for s in values['score']],
        'ranks': [int(r) for r in values['rank']],
        'kills': kills,
        'faults': faults,
        'duration_s': round(time.monotonic() - t0, 3),
        'replay': replay_rel,
    }


async def _run_escort_one(referee: Path, workers_by_pid: dict[int, Path], styles: list[str],
                          map_id: str, spawn_seats: tuple[int, int, int], seed: int,
                          replay_path: Path | None, game_root: Path) -> dict:
    procs: list[asyncio.subprocess.Process] = []
    workers: dict[int, asyncio.subprocess.Process] = {}
    try:
        for pid, binary in workers_by_pid.items():
            proc = await asyncio.create_subprocess_exec(
                str(binary), '--map', map_id,
                cwd=str(game_root),
                stdin=asyncio.subprocess.PIPE,
                stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.PIPE,
                limit=escort_match.RESPONSE_BYTES,
            )
            workers[pid] = proc
            procs.append(proc)

        args = [
            str(referee),
            '--map', map_id,
            '--seats', ','.join(map(str, spawn_seats)),
            '--seed', str(seed),
            '--progs', ','.join('0' if p in workers else '-1' for p in range(12)),
            '--styles', ','.join(styles),
            '--names', 'Team0,Team1,Team2',
        ]
        if replay_path is not None:
            args.extend(['--replay', str(replay_path)])
        ref = await asyncio.create_subprocess_exec(
            *args,
            cwd=str(game_root),
            stdin=asyncio.subprocess.PIPE,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
            limit=escort_match.REFEREE_LINE_BYTES,
        )
        procs.append(ref)

        async def relay() -> dict:
            last_pid = None
            while True:
                line = await ref.stdout.readline()
                if not line:
                    err = (await ref.stderr.read()).decode('utf-8', 'replace').strip()
                    raise RuntimeError(f'裁判异常退出（最后决策席位 {last_pid}）：{err[-600:]}')
                clean = line.rstrip(b'\r\n')
                if clean.startswith(b'R '):
                    result = json.loads(clean[2:].decode('utf-8'))
                    await ref.wait()
                    return result
                parts = clean.split(b' ', 2)
                if len(parts) == 3 and parts[0] == b'E' and parts[1].isdigit():
                    raise RuntimeError(f'席位 {int(parts[1])} 返回无效决策: {parts[2].decode("utf-8", "replace")}')
                if len(parts) != 3 or parts[0] != b'Q' or not parts[1].isdigit():
                    raise RuntimeError(f'裁判协议输出异常: {clean[:120]!r}')
                pid = int(parts[1])
                worker = workers.get(pid)
                if worker is None:
                    raise RuntimeError(f'裁判请求了未启动的席位 {pid}')
                worker.stdin.write(parts[2] + b'\n')
                await worker.stdin.drain()
                try:
                    reply = await asyncio.wait_for(worker.stdout.readline(), escort_match.DECISION_SECONDS)
                except asyncio.TimeoutError as exc:
                    raise RuntimeError(f'席位 {pid} 单步决策超时') from exc
                if not reply:
                    werr = (await worker.stderr.read()).decode('utf-8', 'replace').strip()
                    raise RuntimeError(f'席位 {pid} 进程提前退出: {werr[-400:]}')
                ref.stdin.write(reply.rstrip(b'\r\n') + b'\n')
                await ref.stdin.drain()
                last_pid = pid

        return await asyncio.wait_for(relay(), escort_match.MATCH_SECONDS)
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


class PrebuiltRunner:
    """Pre-compiles all required binaries once, then executes individual matches thread-safely."""

    def __init__(self, game, schedule: dict, out_dir: Path, replay_limit: int):
        self.game = game
        self.schedule = schedule
        self.out_dir = out_dir
        self.replay_dir = out_dir / 'replays'
        self.replay_limit = replay_limit
        self.mode = game.mode
        self._prepare()

    def _prepare(self) -> None:
        game = self.game
        cache = ROOT / 'output/cache' / game.id
        if self.mode == 'ffa':
            self.entrants = {row['id']: row for row in self.schedule['entrants']}
            self.trusted = native_match.build_trusted(cache, game.root / 'native')
            self.binaries: dict[str, Path] = {}
            self.hashes: dict[str, str] = {}
            for eid, row in self.entrants.items():
                binary = native_match.build_program(Path(row['path']), cache)
                self.binaries[eid] = binary
                self.hashes[eid] = native_match.hashlib.sha256(binary.read_bytes()).hexdigest()
            self.limits = (['--worker-limits', native_match.windows_worker_limits(game.rules)]
                           if game.limit_workers and os.name == 'nt' else [])
        elif self.mode == 'chain':
            self.entrants = {row['id']: row for row in self.schedule['entrants']}
            native = game.root / 'native'
            self.fields = {m['id']: m for m in chain_match.maps(game.root)}
            self.referee = str(native_match.build_program(native, cache, include=native / 'include', entry='referee.cpp'))
            self.sparring: str | None = None
            self.commands: dict[str, list[str]] = {}
            for eid, row in self.entrants.items():
                if row['kind'] == 'style':
                    if self.sparring is None:
                        self.sparring = str(native_match.build_program(native, cache, include=native / 'include', entry='bot_sparring.cpp'))
                    self.commands[eid] = [self.sparring, '--style', row['style']]
                else:
                    binary = str(native_match.build_program(Path(row['path']), cache, include=native / 'include', entry='bot.cpp'))
                    self.commands[eid] = [binary]
        elif self.mode == 'team_mech':
            self.teams = {row['id']: row for row in self.schedule['teams']}
            self.trusted = {}
            for tool in ('step_referee', 'step_supervisor', 'step_boot'):
                flags = ('-pthread',) if tool != 'step_boot' else ()
                if os.name == 'nt':
                    flags += ('-lshell32',)
                self.trusted[tool] = str(mech_match.compile_sources(game.root / 'native', [tool + '.cpp'], tool, flags))
            self.limits = ['--worker-limits', native_match.windows_worker_limits(game.rules)] if os.name == 'nt' else []
            self.seat_binaries: dict[str, str] = {}
            self.team_loadouts: dict[str, list[dict]] = {}
            for tid, team in self.teams.items():
                pair_bots = [(s['name'], Path(s['path'])) for s in team['seats']]
                self.team_loadouts[tid] = mech_match.loadouts(pair_bots + pair_bots, game.rules)[:2]
                for seat in team['seats']:
                    folder = Path(seat['path']).resolve()
                    key = str(folder)
                    if key not in self.seat_binaries:
                        binary = mech_match.compile_sources(folder, sorted(p.name for p in folder.glob('*.cpp')), 'bot')
                        self.seat_binaries[key] = str(binary)
        elif self.mode == 'team_escort':
            self.teams = {row['id']: row for row in self.schedule['teams']}
            self.referee_path = escort_match.build_referee(game.root, cache)
            self.worker_binaries: dict[str, Path] = {}
            for team in self.teams.values():
                for seat in team['seats']:
                    if seat['kind'] == 'code':
                        key = str(Path(seat['path']).resolve())
                        if key not in self.worker_binaries:
                            self.worker_binaries[key] = escort_match.build_seat_worker(Path(seat['path']), game.root, cache)
            self.rank_points = game.rules.get('scoring', {}).get('rank_points', [30, 15, 0])
        elif self.mode == 'dungeon':
            self.entrants = {row['id']: row for row in self.schedule['entrants']}
        else:
            raise ValueError(f'不支持的游戏模式：{self.mode}')

    def run_match(self, match: dict) -> dict:
        t0 = time.monotonic()
        save_replay = match['index'] <= self.replay_limit
        try:
            if self.mode == 'ffa':
                return self._run_ffa(match, save_replay, t0)
            if self.mode == 'chain':
                return self._run_chain(match, save_replay, t0)
            if self.mode == 'team_mech':
                return self._run_mech(match, save_replay, t0)
            if self.mode == 'team_escort':
                return self._run_escort(match, save_replay, t0)
            raise ValueError(f'不支持的模式：{self.mode}')
        except (Exception, SystemExit) as exc:
            return {
                'index': match['index'],
                'status': 'failed',
                'seed': match['seed'],
                'map': match.get('map'),
                'seats': match.get('seats') or match.get('teams'),
                'duration_s': round(time.monotonic() - t0, 3),
                'error': str(exc)[:1000],
            }

    def _run_ffa(self, match: dict, save_replay: bool, t0: float) -> dict:
        seat_ids = match['seats']
        names = [self.entrants[eid]['name'] for eid in seat_ids]
        supervisor = str(self.trusted['step_supervisor'])
        boot = str(self.trusted['step_boot'])
        commands = [
            [supervisor, *self.limits, '--trusted-local-gated', boot, '--trusted-local', str(self.binaries[eid])]
            for eid in seat_ids
        ]
        prepared = {
            'referee': str(self.trusted['step_referee']),
            'supervisor': supervisor,
            'commands': commands,
            'names': names,
            'local_programs': [{'name': n, 'binary_sha256': self.hashes[eid]} for n, eid in zip(names, seat_ids)],
        }
        result = native_match.run_prepared(prepared, match['seed'], self.game.rules)
        values = result['result']
        raw_faults = values.get('faults', [])
        faults = [len(f) if isinstance(f, list) else int(bool(f)) for f in raw_faults] if len(raw_faults) == len(seat_ids) else [0] * len(seat_ids)
        replay_rel = None
        if save_replay:
            self.replay_dir.mkdir(parents=True, exist_ok=True)
            html_path = self.replay_dir / f"{match['index']:05}.html"
            html_path.write_text(replay.render_html(result, root=self.game.root), encoding='utf-8')
            replay_rel = f'replays/{html_path.name}'
        return {
            'index': match['index'],
            'status': 'ok',
            'seed': match['seed'],
            'map': match['map'],
            'seats': seat_ids,
            'scores': [round(float(s), 4) for s in values['score']],
            'ranks': [int(r) for r in values['rank']],
            'kills': [int(k) for k in values['kills']],
            'faults': faults,
            'duration_s': round(time.monotonic() - t0, 3),
            'replay': replay_rel,
        }

    def _run_chain(self, match: dict, save_replay: bool, t0: float) -> dict:
        seat_ids = match['seats']
        names = [self.entrants[eid]['name'] for eid in seat_ids]
        cmds = [self.commands[eid] for eid in seat_ids]
        field = self.fields[match['map']]
        doc = asyncio.run(chain_match.run_match((self.referee, cmds), names, self.game.rules, field, match['seed']))
        rslt = doc['RSLT']
        scores = [round(float(rslt['scores'][str(k)]) * 100.0, 4) for k in range(len(seat_ids))]
        kills = [int(p['kills']) for p in doc['FRAM'][-1]['players']]
        ranks = [rslt['ranks'].index(k) + 1 for k in range(len(seat_ids))]
        faults = [0] * len(seat_ids)
        for f in rslt.get('faults', []):
            s_idx = int(f['seat'])
            if 0 <= s_idx < len(faults):
                faults[s_idx] += 1
        replay_rel = None
        if save_replay:
            self.replay_dir.mkdir(parents=True, exist_ok=True)
            json_path = self.replay_dir / f"{match['index']:05}.json"
            json_path.write_text(json.dumps(doc, ensure_ascii=False, separators=(',', ':')), encoding='utf-8')
            replay_rel = f'replays/{json_path.name}'
        return {
            'index': match['index'],
            'status': 'ok',
            'seed': match['seed'],
            'map': match['map'],
            'seats': seat_ids,
            'scores': scores,
            'ranks': ranks,
            'kills': kills,
            'faults': faults,
            'winner': seat_ids[rslt['winner']] if rslt.get('winner') is not None else None,
            'duration_s': round(time.monotonic() - t0, 3),
            'replay': replay_rel,
        }

    def _run_mech(self, match: dict, save_replay: bool, t0: float) -> dict:
        blue_id, orange_id = match['teams']
        blue, orange = self.teams[blue_id], self.teams[orange_id]
        four_seats = blue['seats'] + orange['seats']
        supervisor = self.trusted['step_supervisor']
        boot = self.trusted['step_boot']
        commands = [
            [supervisor, *self.limits, '--trusted-local-gated', boot, '--trusted-local',
             self.seat_binaries[str(Path(s['path']).resolve())]]
            for s in four_seats
        ]
        setup = (
            self.trusted['step_referee'],
            {
                'supervisor': supervisor,
                'commands': commands,
                'names': [s['name'] for s in four_seats],
                'rules': self.game.rules,
                'loadouts': self.team_loadouts[blue_id] + self.team_loadouts[orange_id],
            },
        )
        paints = [s.get('skin') for s in four_seats]
        mech_names = [s.get('mechName', '') for s in four_seats]
        doc = mech_match.run_match(setup, match['seed'], paints, mech_names)
        winner_team, kills, scores, ranks, _ = mech_match.played(doc)
        team_scores = [round(float(scores[0] + scores[1]), 4), round(float(scores[2] + scores[3]), 4)]
        team_kills = [int(kills[0] + kills[1]), int(kills[2] + kills[3])]
        raw_faults = doc['result']['faults']
        team_faults = [len(raw_faults[0]) + len(raw_faults[1]), len(raw_faults[2]) + len(raw_faults[3])]
        if winner_team == 0:
            team_ranks = [1, 2]
        elif winner_team == 1:
            team_ranks = [2, 1]
        else:
            team_ranks = [1, 1]
        replay_rel = None
        if save_replay:
            self.replay_dir.mkdir(parents=True, exist_ok=True)
            json_path = self.replay_dir / f"{match['index']:05}.json"
            json_path.write_text(json.dumps(doc, ensure_ascii=False, separators=(',', ':')), encoding='utf-8')
            replay_rel = f'replays/{json_path.name}'
        return {
            'index': match['index'],
            'status': 'ok',
            'seed': match['seed'],
            'map': doc['header']['stage']['map'],
            'teams': [blue_id, orange_id],
            'scores': team_scores,
            'ranks': team_ranks,
            'kills': team_kills,
            'faults': team_faults,
            'winner': [blue_id, orange_id][winner_team] if winner_team in (0, 1) else None,
            'duration_s': round(time.monotonic() - t0, 3),
            'replay': replay_rel,
        }

    def _run_escort(self, match: dict, save_replay: bool, t0: float) -> dict:
        team_ids = match['teams']
        workers_by_pid: dict[int, Path] = {}
        styles = ['starter'] * 12
        slots_meta = []
        team_names = []
        for t_idx, tid in enumerate(team_ids):
            team = self.teams[tid]
            team_names.append(team['name'])
            for s_idx, seat in enumerate(team['seats']):
                pid = t_idx * 4 + s_idx
                if seat['kind'] == 'builtin':
                    styles[pid] = seat['style']
                else:
                    workers_by_pid[pid] = self.worker_binaries[str(Path(seat['path']).resolve())]
                slots_meta.append({
                    'seat': pid, 'team': t_idx, 'entrant': seat['entrant'],
                    'character': seat['character'], 'label': seat['label'],
                    'model': 'unknown', 'harness': 'unknown',
                })

        replay_path: Path | None = None
        replay_rel = None
        if save_replay:
            self.replay_dir.mkdir(parents=True, exist_ok=True)
            replay_path = self.replay_dir / f"{match['index']:05}.json"
            replay_rel = f'replays/{replay_path.name}'

        res = asyncio.run(_run_escort_one(
            self.referee_path, workers_by_pid, styles, match['map'],
            tuple(match['spawn_seats']), match['seed'], replay_path, self.game.root,
        ))
        if replay_path is not None and replay_path.is_file():
            escort_match._attach_replay_seats(replay_path, slots_meta, team_names)

        places = [max(1, min(3, int(p))) for p in (res.get('places') or [1, 2, 3])]
        progress_vals = [round(float(p), 2) for p in (res.get('progress') or [0.0, 0.0, 0.0])]
        scores = [int(self.rank_points[p - 1]) for p in places]
        team_kills = [0, 0, 0]
        for st in res.get('player_stats') or []:
            t = int(st.get('team', 0))
            if 0 <= t < 3:
                team_kills[t] += int(st.get('kills', 0))
        winner_idx = res.get('winner')
        return {
            'index': match['index'],
            'status': 'ok',
            'seed': match['seed'],
            'map': match['map'],
            'teams': team_ids,
            'scores': scores,
            'ranks': places,
            'kills': team_kills,
            'progress': progress_vals,
            'faults': [0, 0, 0],
            'winner': team_ids[winner_idx] if isinstance(winner_idx, int) and 0 <= winner_idx < 3 else None,
            'duration_s': round(time.monotonic() - t0, 3),
            'replay': replay_rel,
        }


def _aggregate(schedule: dict, records: dict[int, dict]) -> dict:
    is_team = schedule['mode'] in ('team_mech', 'team_escort')
    entities = schedule['teams'] if is_team else schedule['entrants']
    stats = {
        row['id']: {
            'id': row['id'],
            'name': row['name'],
            'custom': bool(row.get('custom')),
            'matches': 0,
            'total_score': 0.0,
            'wins': 0,
            'draws': 0,
            'rank_sum': 0.0,
            'kills': 0,
            'faults': 0,
            'progress_sum': 0.0,
        }
        for row in entities
    }

    ok_count = 0
    failed_count = 0
    for rec in records.values():
        if rec.get('status') != 'ok':
            failed_count += 1
            continue
        ok_count += 1
        ids = rec['teams'] if is_team else rec['seats']
        scores = rec['scores']
        ranks = rec['ranks']
        kills = rec['kills']
        faults = rec.get('faults') or [0] * len(ids)
        progress = rec.get('progress')
        winner_id = rec.get('winner')
        is_draw = (schedule['mode'] == 'team_mech' and winner_id is None)
        for i, eid in enumerate(ids):
            row = stats[eid]
            row['matches'] += 1
            row['total_score'] += float(scores[i])
            row['rank_sum'] += float(ranks[i])
            row['kills'] += int(kills[i])
            row['faults'] += int(faults[i])
            if progress:
                row['progress_sum'] += float(progress[i])
            if is_draw:
                row['draws'] += 1
            elif winner_id is not None:
                row['wins'] += int(eid == winner_id)
            else:
                row['wins'] += int(ranks[i] == 1)

    rows = []
    for row in stats.values():
        m = row['matches']
        entry = {
            'id': row['id'],
            'name': row['name'],
            'custom': row['custom'],
            'matches': m,
            'avg_score': round(row['total_score'] / m, 2) if m else 0.0,
            'total_score': round(row['total_score'], 2),
            'wins': row['wins'],
            'win_rate': round(row['wins'] * 100.0 / m, 2) if m else 0.0,
            'avg_rank': round(row['rank_sum'] / m, 3) if m else 0.0,
            'avg_kills': round(row['kills'] / m, 2) if m else 0.0,
            'faults': row['faults'],
        }
        if schedule['mode'] == 'team_mech':
            entry['draws'] = row['draws']
        if schedule['mode'] == 'team_escort':
            entry['avg_progress'] = round(row['progress_sum'] / m, 1) if m else 0.0
        rows.append(entry)

    rows.sort(key=lambda r: (-r['avg_score'], -r['win_rate'], r['avg_rank'], -r['avg_kills'], r['name']))
    for rank, row in enumerate(rows, start=1):
        row['rank'] = rank

    return {
        'game': schedule['game'],
        'mode': schedule['mode'],
        'seed': schedule['seed'],
        'map': schedule['map'],
        'total_scheduled': len(schedule['matches']),
        'completed': ok_count,
        'failed': failed_count,
        'updated': _now_iso(),
        'leaderboard': rows,
    }


def _render_markdown(summary: dict) -> str:
    mode = summary['mode']
    lines = [
        f"# AI Arena 批量循环赛总榜（{summary['game']}）",
        '',
        f"- 已完成：`{summary['completed']} / {summary['total_scheduled']}` 局（失败 `{summary['failed']}` 局）",
        f"- 起始种子：`{summary['seed']}` · 地图：`{summary['map']}` · 更新时间：`{summary['updated']}`",
        '',
    ]
    if mode == 'team_escort':
        lines.append('| 排名 | 战队 | 场数 | 场均分 | 总分 | 胜场 | 胜率 | 场均进度 | 场均击杀 |')
        lines.append('| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |')
        for r in summary['leaderboard']:
            lines.append(
                f"| {r['rank']} | {r['name']} | {r['matches']} | {r['avg_score']:.2f} | {r['total_score']:.1f} | "
                f"{r['wins']} | {r['win_rate']:.1f}% | {r['avg_progress']:.1f}% | {r['avg_kills']:.2f} |"
            )
    elif mode == 'team_mech':
        lines.append('| 排名 | 战队 | 场数 | 场均分 | 胜场 | 平局 | 胜率 | 场均击杀 | 故障 |')
        lines.append('| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |')
        for r in summary['leaderboard']:
            lines.append(
                f"| {r['rank']} | {r['name']} | {r['matches']} | {r['avg_score']:.2f} | "
                f"{r['wins']} | {r['draws']} | {r['win_rate']:.1f}% | {r['avg_kills']:.2f} | {r['faults']} |"
            )
    else:
        lines.append('| 排名 | 选手 | 场数 | 场均分 | 总分 | 第一名 | 胜率 | 场均名次 | 场均击杀 | 故障 |')
        lines.append('| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |')
        for r in summary['leaderboard']:
            lines.append(
                f"| {r['rank']} | {r['name']} | {r['matches']} | {r['avg_score']:.2f} | {r['total_score']:.1f} | "
                f"{r['wins']} | {r['win_rate']:.1f}% | {r['avg_rank']:.2f} | {r['avg_kills']:.2f} | {r['faults']} |"
            )
    return '\n'.join(lines) + '\n'


def _print_dry_run(schedule: dict) -> None:
    is_team = schedule['mode'] in ('team_mech', 'team_escort')
    entities = schedule['teams'] if is_team else schedule['entrants']
    counts = Counter()
    for m in schedule['matches']:
        for eid in (m['teams'] if is_team else m['seats']):
            counts[eid] += 1
    print(f"游戏：{schedule['game']}（mode={schedule['mode']}）")
    print(f"参赛单位：{len(entities)} · 组合统计：{schedule['combo_totals']} · 计划总局数：{len(schedule['matches'])}")
    print(f"起始种子：{schedule['seed']} · 地图：{schedule['map']}")
    print('各参赛单位计划场数：')
    for row in entities:
        tag = ' [自定义]' if row.get('custom') else ''
        print(f"  - {row['name']} ({row['id']}){tag}: {counts[row['id']]} 局")


def _load_ledger(path: Path) -> dict[int, dict]:
    records: dict[int, dict] = {}
    if not path.is_file():
        return records
    for line in path.read_text(encoding='utf-8').splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            rec = json.loads(line)
        except ValueError:
            continue
        idx = rec.get('index')
        if isinstance(idx, int):
            if rec.get('status') == 'ok' or idx not in records:
                records[idx] = rec
    return records


def run_tournament(schedule: dict, out_dir: Path, workers: int, replay_limit: int) -> dict:
    game = public_match.GAMES[schedule['game']]
    out_dir.mkdir(parents=True, exist_ok=True)
    sched_path = out_dir / 'schedule.json'
    if not sched_path.is_file():
        sched_path.write_text(json.dumps(schedule, ensure_ascii=False, indent=2), encoding='utf-8')

    ledger_path = out_dir / 'ledger.jsonl'
    records = _load_ledger(ledger_path)
    done_ok = {idx for idx, rec in records.items() if rec.get('status') == 'ok'}
    pending = [m for m in schedule['matches'] if m['index'] not in done_ok]
    total = len(schedule['matches'])

    if not pending:
        print(f'全部 {total} 局已完成，直接汇总结果。')
    else:
        print(f"正在编译并准备 {schedule['game']}（已完成 {len(done_ok)}/{total}，待跑 {len(pending)} 局，并发 {workers}）...", flush=True)
        runner = PrebuiltRunner(game, schedule, out_dir, replay_limit)
        started = time.monotonic()
        completed_now = 0
        failed_now = 0
        lock = threading.Lock()

        def record_result(rec: dict, fh) -> None:
            nonlocal completed_now, failed_now
            with lock:
                fh.write(json.dumps(rec, ensure_ascii=False, separators=(',', ':')) + '\n')
                fh.flush()
                records[rec['index']] = rec
                if rec.get('status') == 'ok':
                    completed_now += 1
                else:
                    failed_now += 1
                done_total = len(done_ok) + completed_now
                elapsed = max(0.001, time.monotonic() - started)
                rate = (completed_now + failed_now) / elapsed
                left = len(pending) - (completed_now + failed_now)
                eta = _fmt_duration(left / rate) if rate > 0 else '?'
                pct = done_total * 100.0 / total if total else 100.0
                print(
                    f'\r进度 {done_total}/{total} ({pct:5.1f}%) | 速度 {rate:5.2f} 局/秒 | 剩余约 {eta} | 失败 {failed_now}   ',
                    end='', flush=True,
                )

        with ledger_path.open('a', encoding='utf-8') as fh:
            if game.mode == 'dungeon':
                entrants_by_id = runner.entrants
                replay_dir_str = str(out_dir / 'replays') if replay_limit > 0 else ''
                work_items = [
                    (m, entrants_by_id, replay_dir_str, m['index'] <= replay_limit)
                    for m in pending
                ]
                with ProcessPoolExecutor(max_workers=workers) as pool:
                    futures = {pool.submit(_run_dungeon_worker, item): item[0] for item in work_items}
                    for fut in as_completed(futures):
                        m = futures[fut]
                        try:
                            rec = fut.result()
                        except Exception as exc:
                            rec = {'index': m['index'], 'status': 'failed', 'seed': m['seed'],
                                   'map': m['map'], 'seats': m['seats'], 'error': str(exc)[:1000]}
                        record_result(rec, fh)
            else:
                with ThreadPoolExecutor(max_workers=workers) as pool:
                    futures = {pool.submit(runner.run_match, m): m for m in pending}
                    for fut in as_completed(futures):
                        rec = fut.result()
                        record_result(rec, fh)
        print()

    summary = _aggregate(schedule, records)
    md = _render_markdown(summary)
    (out_dir / 'summary.json').write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding='utf-8')
    (out_dir / 'leaderboard.md').write_text(md, encoding='utf-8')
    print()
    print(md)
    print(f"结果已保存至：{out_dir.resolve()}")
    return summary


def main(argv: list[str] | None = None) -> int:
    default_workers = max(1, min(8, (os.cpu_count() or 2) // 2))
    parser = argparse.ArgumentParser(description='AI Arena 跨游戏多组合批量循环赛工具')
    parser.add_argument('--game', choices=public_match.GAMES, help='游戏 ID（knockback / smash / escort / chain / dungeon / mech）')
    parser.add_argument('--entrants', nargs='+', help='FFA 游戏参赛池：all（默认，全部内置正式选手）/ all+practice / practice / none，链球大战另有 extra1 / extra2（番外上、下半场），或空格分隔的选手 ID')
    parser.add_argument('--bot', action='append', help='加入自定义程序：路径 或 名称=路径（可多次传入）')
    parser.add_argument('--team', action='append', help='团队赛自定义队伍：机甲用 队名=席位1,席位2；推车用 队名=席1,席2,席3,席4（可多次传入）')
    parser.add_argument('--bracket', help='团队赛内置阵容分组：机甲默认 team2（可选 team1 / solo / practice / none）；推车默认 ep1（可选 practice / ep1+practice / none）')
    parser.add_argument('--ally', default='baseline', help='机甲大战使用 --bot 时的默认队友 ID（默认 baseline）')
    parser.add_argument('--teammates', help='推车护送使用 --bot 时其余 3 席的队友 ID（不填则 4 席全用你的程序）')
    parser.add_argument('--players', help='FFA 每局人数，支持单值（如 4）或逗号分隔多档（如 4,5,6,7,8）')
    parser.add_argument('--rounds', type=int, help='全组合循环轮数（覆盖全部组合 × N 轮；与 --games 二选一，均不填默认 1 轮）')
    parser.add_argument('--games', type=int, help='指定总对局数（如 10000、50000；自动先铺满全组合再均衡补足）')
    parser.add_argument('--focus', action='store_true', help='只跑包含自定义 --bot / --team 的组合（适合专门评测自己的程序）')
    parser.add_argument('--map', default='all', help='地图 ID，或 all 轮换全部地图（默认 all）')
    parser.add_argument('--seed', type=int, default=1, help='起始随机种子（默认 1）')
    parser.add_argument('--workers', type=int, default=default_workers, help=f'并行局数（默认 {default_workers}）')
    parser.add_argument('--replays', type=int, default=0, help='最多保存前 N 局完整回放文件（默认 0，不占磁盘）')
    parser.add_argument('--out', type=Path, help='结果输出目录（默认 output/tournament-<game>-<时间戳>）')
    parser.add_argument('--resume', type=Path, help='断点续跑：传入上次运行的输出目录，自动跳过已完成局')
    parser.add_argument('--dry-run', action='store_true', help='只打印排赛统计和各选手场数，不实际运行对局')
    args = parser.parse_args(argv)

    try:
        if args.workers < 1:
            raise ValueError('--workers 至少为 1')
        if args.replays < 0:
            raise ValueError('--replays 不能为负数')
        if args.resume:
            out_dir = args.resume.expanduser().resolve()
            sched_path = out_dir / 'schedule.json'
            if not sched_path.is_file():
                raise ValueError(f'断点续跑目录中找不到 schedule.json：{out_dir}')
            schedule = json.loads(sched_path.read_text(encoding='utf-8'))
            if args.dry_run:
                _print_dry_run(schedule)
                return 0
            run_tournament(schedule, out_dir, args.workers, args.replays)
            return 0

        if not args.game:
            parser.error('需要指定 --game（或使用 --resume 续跑已有目录）')
        if args.rounds is not None and args.games is not None:
            raise ValueError('--rounds 和 --games 请二选一')
        if args.rounds is not None and args.rounds < 1:
            raise ValueError('--rounds 至少为 1')
        if args.games is not None and args.games < 1:
            raise ValueError('--games 至少为 1')

        game = public_match.GAMES[args.game]
        if game.mode == 'team_mech':
            bracket = args.bracket or 'team2'
            teams, custom_ids = _resolve_mech_teams(game, bracket, args.team, args.bot, args.ally)
            schedule = _schedule_mech(game, teams, custom_ids, args.rounds, args.games, args.seed, args.map, args.focus)
        elif game.mode == 'team_escort':
            bracket = args.bracket or 'ep1'
            teams, custom_ids = _resolve_escort_teams(game, bracket, args.team, args.bot, args.teammates)
            schedule = _schedule_escort(game, teams, custom_ids, args.rounds, args.games, args.seed, args.map, args.focus)
        else:
            pool, custom_ids = _resolve_ffa_pool(game, args.entrants, args.bot)
            counts = _parse_player_counts(args.players, game, len(pool))
            schedule = _schedule_ffa(game, pool, custom_ids, counts, args.rounds, args.games, args.seed, args.map, args.focus)

        if args.dry_run:
            _print_dry_run(schedule)
            return 0

        stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
        out_dir = (args.out or (ROOT / 'output' / f'tournament-{game.id}-{stamp}')).expanduser().resolve()
        run_tournament(schedule, out_dir, args.workers, args.replays)
        return 0
    except (ValueError, OSError, native_match.CompileError, RuntimeError) as exc:
        parser.exit(1, f'\n出错：{exc}\n')


if __name__ == '__main__':
    raise SystemExit(main())
