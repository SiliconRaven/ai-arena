"""Local team collaboration, mail, meeting, timer and practice hub for AI Mech (2v2) and AI Escort (4v4v4).

Lets users run 2 agents (Mech) or 4 agents (Escort) together locally using the exact original
workspace scripts (`team.py`, `practice.py`, `team_mail.py`, `team_meeting.py`, `team_practice.py`,
`clock.py`, etc.) without modifying the archived `workspace.zip`.

Examples:
    # Prepare 2 isolated workspaces for Mech and start the local team hub (60 min timer):
    python -m arena.team_hub --game mech --prepare output/mech-team --hard-minutes 60 --earliest-minutes 50

    # Prepare 4 isolated workspaces for Escort and start the local team hub (80 min timer):
    python -m arena.team_hub --game escort --prepare output/escort-team --hard-minutes 80 --earliest-minutes 60
"""
from __future__ import annotations

import argparse
import asyncio
import base64
import datetime
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import re
import shutil
import threading
import time
from urllib.parse import urlsplit
import uuid
import zipfile

from arena import ROOT, escort_match, mech_match, native_match, public_match


def _now_iso() -> str:
    return datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds')


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _program_sha256(files_b64: dict[str, str]) -> str:
    entries = []
    for rel in sorted(files_b64):
        raw = base64.b64decode(files_b64[rel])
        entries.append(f'{_sha256_bytes(raw)}  {rel}\n')
    return _sha256_bytes(''.join(entries).encode('utf-8'))


def _materialize_files(folder: Path, files_b64: dict[str, str]) -> None:
    folder.mkdir(parents=True, exist_ok=True)
    for rel, b64 in files_b64.items():
        clean = Path(rel)
        if clean.is_absolute() or '..' in clean.parts:
            raise ValueError(f'非法相对路径：{rel}')
        target = folder / clean
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(base64.b64decode(b64))


# ---------------------------------------------------------------------------
# Workspace preparation (--prepare DIR)
# ---------------------------------------------------------------------------

def prepare_mech_workspaces(
    dest: Path,
    *,
    port: int,
    round_num: int,
    hard_minutes: float,
    earliest_minutes: float,
    seat_names: list[str],
    start_epoch: float,
) -> list[dict]:
    """Unpack 2 isolated Mech starter workspaces wired to the local hub."""
    zpath = public_match.MECH.root / 'workspace.zip'
    if not zpath.is_file():
        raise ValueError(f'找不到 {zpath}')
    dest.mkdir(parents=True, exist_ok=True)
    rtag = f'round-{round_num}'
    starter_prefix = f'workspace/{rtag}/starter/'
    prompt_candidates = [
        f'workspace/{rtag}/prompts/astra-deepseek/seat-0/prompt.txt',
        f'workspace/{rtag}/prompts/astra-deepseek/seat-1/prompt.txt',
    ]
    info = []
    with zipfile.ZipFile(zpath) as zf:
        starter_entries = [m for m in zf.infolist() if m.filename.startswith(starter_prefix) and not m.is_dir()]
        for seat in (0, 1):
            seat_dir = (dest / f'seat-{seat}').resolve()
            if seat_dir.exists():
                shutil.rmtree(seat_dir)
            seat_dir.mkdir(parents=True, exist_ok=True)
            for member in starter_entries:
                rel = member.filename.removeprefix(starter_prefix)
                out = seat_dir / rel
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_bytes(zf.read(member.filename))
            # Pre-seed submission/ from baseline/ so the agent can start immediately.
            sub_dir = seat_dir / 'submission'
            if not sub_dir.exists() and (seat_dir / 'baseline').is_dir():
                shutil.copytree(seat_dir / 'baseline', sub_dir)
            # Copy original seat prompt into workspace root as PROMPT.md.
            p_entry = prompt_candidates[seat]
            if p_entry in zf.namelist():
                (seat_dir / 'PROMPT.md').write_bytes(zf.read(p_entry))
            # Write per-seat hub config right inside this seat's directory.
            token = f'mech-seat-{seat}'
            cfg = {
                'address': f'127.0.0.1:{port}',
                'token': token,
                'seat': seat,
                'name': seat_names[seat],
                'start_epoch': start_epoch,
                'earliest_minutes': earliest_minutes,
                'hard_minutes': hard_minutes,
            }
            (seat_dir / '.team_hub.json').write_text(json.dumps(cfg, ensure_ascii=False, indent=2), encoding='utf-8')
            # Point this unpacked copy's practice.py & clock.py to its own .team_hub.json (zero env vars needed!).
            prac_py = seat_dir / 'practice.py'
            if prac_py.is_file():
                txt = prac_py.read_text(encoding='utf-8')
                txt = txt.replace(
                    'SETTINGS = Path.home() / ".mech-lab" / "practice.json"',
                    'SETTINGS = Path(__file__).resolve().parent / ".team_hub.json"',
                )
                prac_py.write_text(txt, encoding='utf-8')
            clk_py = seat_dir / 'clock.py'
            if clk_py.is_file():
                txt = clk_py.read_text(encoding='utf-8')
                txt = txt.replace(
                    'WINDOW_FILE = Path.home() / ".mech-lab" / "clock.json"',
                    'WINDOW_FILE = Path(__file__).resolve().parent / ".team_hub.json"',
                )
                clk_py.write_text(txt, encoding='utf-8')
            info.append({'seat': seat, 'name': seat_names[seat], 'token': token, 'dir': str(seat_dir)})
    return info


def prepare_escort_workspaces(
    dest: Path,
    *,
    port: int,
    hard_minutes: float,
    earliest_minutes: float,
    seat_names: list[str],
    start_epoch: float,
) -> list[dict]:
    """Unpack 4 isolated Escort workspaces wired to the local hub."""
    zpath = public_match.ESCORT.root / 'workspace.zip'
    if not zpath.is_file():
        raise ValueError(f'找不到 {zpath}')
    dest.mkdir(parents=True, exist_ok=True)
    ws_prefix = 'workspace/'
    info = []
    with zipfile.ZipFile(zpath) as zf:
        ws_entries = [m for m in zf.infolist() if m.filename.startswith(ws_prefix) and not m.is_dir()]
        for slot in range(4):
            slot_dir = (dest / f'slot-{slot}').resolve()
            if slot_dir.exists():
                shutil.rmtree(slot_dir)
            slot_dir.mkdir(parents=True, exist_ok=True)
            for member in ws_entries:
                rel = member.filename.removeprefix(ws_prefix)
                out = slot_dir / rel
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_bytes(zf.read(member.filename))
            # Put this slot's exact role prompt at PROMPT.md (slot-0 captain, slot-1..3 members).
            role_prompt = slot_dir / 'prompts' / f'team-1-slot-{slot}.md'
            if role_prompt.is_file():
                shutil.copyfile(role_prompt, slot_dir / 'PROMPT.md')
            token = f'escort-slot-{slot}'
            cfg = {
                'team_service_url': f'http://127.0.0.1:{port}',
                'team_token': token,
                'slot': slot,
                'name': seat_names[slot],
                'start_epoch': start_epoch,
                'hard_seconds': round(hard_minutes * 60.0, 1),
                'earliest_seconds': round(earliest_minutes * 60.0, 1),
            }
            (slot_dir / '.team_hub.json').write_text(json.dumps(cfg, ensure_ascii=False, indent=2), encoding='utf-8')
            # Wire unpacked scripts to read their own .team_hub.json instead of /home/agent/.mech-lab/*.json.
            for script in ('team_mail.py', 'team_meeting.py', 'team_practice.py', 'team_review.py', 'team_submit.py', 'opening_statement.py'):
                sp = slot_dir / script
                if sp.is_file():
                    txt = sp.read_text(encoding='utf-8')
                    txt = txt.replace(
                        'Path("/home/agent/.mech-lab/team.json")',
                        '(Path(__file__).resolve().parent / ".team_hub.json")',
                    )
                    if script == 'team_practice.py':
                        txt = txt.replace('os.environ.get("ESCORT_SLOT", "0")', f'os.environ.get("ESCORT_SLOT", "{slot}")')
                    sp.write_text(txt, encoding='utf-8')
            clk = slot_dir / 'clock.py'
            if clk.is_file():
                txt = clk.read_text(encoding='utf-8')
                txt = txt.replace(
                    'Path("/home/agent/.mech-lab/clock.json")',
                    '(Path(__file__).resolve().parent / ".team_hub.json")',
                ).replace(
                    'Path("/home/agent/.mech-lab/team.json")',
                    '(Path(__file__).resolve().parent / ".team_hub.json")',
                )
                clk.write_text(txt, encoding='utf-8')
            info.append({'slot': slot, 'name': seat_names[slot], 'token': token, 'dir': str(slot_dir)})
    return info


# ---------------------------------------------------------------------------
# AI Mech Team Hub State
# ---------------------------------------------------------------------------

class MechTeamHub:
    def __init__(self, state_dir: Path, seat_names: list[str], hard_minutes: float, earliest_minutes: float, start_epoch: float):
        self.game = public_match.MECH
        self.rules = self.game.rules
        self.state_dir = state_dir
        self.state_dir.mkdir(parents=True, exist_ok=True)
        self.published_dir = state_dir / 'published'
        self.published_dir.mkdir(parents=True, exist_ok=True)
        self.lock = threading.Lock()
        self.seat_names = seat_names[:2]
        self.tokens = {f'mech-seat-{i}': i for i in range(2)}
        # Allow short aliases too for manual env var use.
        self.tokens.update({'seat0': 0, 'seat1': 1})
        self.start_epoch = start_epoch
        self.hard_minutes = hard_minutes
        self.earliest_minutes = earliest_minutes
        self.mail: list[dict] = []
        self.read_cursor = {0: 0, 1: 0}
        self.versions: list[dict] = []  # {version, owner, folder, loadout, mech_name, style, sha256, ts}
        self.version_by_id: dict[str, dict] = {}
        self.own_by_sha: dict[str, Path] = {}
        self.openings: dict[int, dict] = {}
        self.finalized: dict[int, dict] = {}
        self.batches: list[dict] = []
        self.notes: list[dict] = []
        self._msg_seq = 0
        self._batch_seq = 0
        self._receipt_seq = 0
        self._practice_by_name = {row['id']: self.game.practice_root / row['id'] for row in self.game.practice()}
        self._practice_info = [
            {'name': row['id'], 'style': f"{row['name']}（{row['loadout']['chassis']}/{row['loadout']['weapon']}/{row['loadout']['module']}）"}
            for row in self.game.practice()
        ]
        self._trusted: dict[str, str] | None = None

    def _ensure_trusted(self) -> dict[str, str]:
        if self._trusted is not None:
            return self._trusted
        trusted = {}
        for tool in ('step_referee', 'step_supervisor', 'step_boot'):
            flags = ('-pthread',) if tool != 'step_boot' else ()
            if mech_match.os.name == 'nt':
                flags += ('-lshell32',)
            trusted[tool] = str(mech_match.compile_sources(self.game.root / 'native', [tool + '.cpp'], tool, flags))
        self._trusted = trusted
        return trusted

    def auth(self, token: str | None) -> int | None:
        if not token:
            return None
        return self.tokens.get(token.strip())

    def _unread(self, seat: int) -> int:
        cur = self.read_cursor[seat]
        return sum(1 for m in self.mail if m['to'] == seat and m['id'] > cur)

    def _next_receipt(self, prefix: str) -> str:
        self._receipt_seq += 1
        return f'{prefix}-{self._receipt_seq}'

    def _save_snapshot(self) -> None:
        doc = {
            'game': 'mech',
            'updated': _now_iso(),
            'start_epoch': self.start_epoch,
            'hard_minutes': self.hard_minutes,
            'earliest_minutes': self.earliest_minutes,
            'seats': self.seat_names,
            'mail': self.mail,
            'versions': [{k: v for k, v in row.items() if k != 'folder'} for row in self.versions],
            'openings': self.openings,
            'finalized': {str(k): {kk: vv for kk, vv in v.items() if kk != 'folder'} for k, v in self.finalized.items()},
            'batches': self.batches[-30:],
        }
        (self.state_dir / 'hub-state.json').write_text(json.dumps(doc, ensure_ascii=False, indent=2), encoding='utf-8')

    def _compile_and_validate(self, folder: Path, label: str) -> tuple[Path, dict]:
        pair = [(label, folder), (label, folder)]
        kit = mech_match.loadouts(pair + pair, self.rules)[0]
        binary = mech_match.compile_sources(folder, sorted(p.name for p in folder.glob('*.cpp')), 'bot')
        return binary, kit

    def _store_program(self, files_b64: dict[str, str], prefix: str) -> tuple[str, Path]:
        sha = _program_sha256(files_b64)
        folder = self.published_dir / f'{prefix}-{sha[:12]}'
        if not (folder / 'bot.cpp').is_file():
            _materialize_files(folder, files_b64)
        self.own_by_sha[sha] = folder
        return sha, folder

    def handle_get(self, path: str, seat: int) -> tuple[int, dict]:
        if path == '/opponents':
            with self.lock:
                return 200, {
                    'ok': True,
                    'opponents': self._practice_info,
                    'min_opponents': 2,
                    'max_opponents': 3,
                    'concurrency': 2,
                    'max_seeds': 24,
                    'note_limit': 600,
                    'own_versions': True,
                    'team_seat': seat,
                    'team_unread': self._unread(seat),
                    'compare': {'max_variants': 8, 'max_lineups': 4, 'max_matches': 60},
                }
        return 404, {'ok': False, 'error': f'unknown path: {path}'}

    def _resolve_opponent(self, name: str) -> tuple[str, Path]:
        if name in self._practice_by_name:
            return name, self._practice_by_name[name]
        if name.startswith('own:'):
            prefix = name[4:]
            for sha, folder in self.own_by_sha.items():
                if sha.startswith(prefix):
                    return f'own-{sha[:8]}', folder
            raise ValueError(f'找不到历史版本 {name}')
        if name in self.version_by_id:
            v = self.version_by_id[name]
            return name, v['folder']
        raise ValueError(f'未知练习对手：{name}（可用：{", ".join(self._practice_by_name)}）')

    def _run_one_mech(self, bots: list[tuple[str, Path, str | None]], seed: int, batch_id: str,
                      compare_tag: dict | None = None) -> dict:
        t0 = time.monotonic()
        trusted = self._ensure_trusted()
        limits = ['--worker-limits', native_match.windows_worker_limits(self.rules)] if mech_match.os.name == 'nt' else []
        try:
            pair_bots = [(n, p) for n, p, _ in bots]
            kits = mech_match.loadouts(pair_bots, self.rules)
            cmds = []
            seat_meta = []
            for idx, (label, folder, sha) in enumerate(bots):
                binary = mech_match.compile_sources(folder, sorted(p.name for p in folder.glob('*.cpp')), 'bot')
                cmds.append([trusted['step_supervisor'], *limits, '--trusted-local-gated', trusted['step_boot'], '--trusted-local', str(binary)])
                seat_meta.append({'seat': idx, 'name': label, 'program_sha256': sha or ''})
            setup = (trusted['step_referee'], {
                'supervisor': trusted['step_supervisor'], 'commands': cmds,
                'names': [n for n, _, _ in bots], 'rules': self.rules, 'loadouts': kits,
            })
            doc = mech_match.run_match(setup, seed, [None] * 4, [''] * 4)
            doc['header']['practice'] = {'batch': batch_id, 'seats': seat_meta}
            doc['header'].setdefault('started_utc', _now_iso())
            doc['header'].setdefault('finished_utc', _now_iso())
            item = {
                'ok': True, 'seed': seed, 'match_id': uuid.uuid4().hex[:10],
                'queue_wait_seconds': 0.0, 'match_seconds': round(time.monotonic() - t0, 2),
                'own_stderr': '', 'replay': doc,
            }
            if compare_tag:
                item['compare'] = compare_tag
            return item
        except (ValueError, native_match.CompileError, RuntimeError) as exc:
            item = {'ok': False, 'seed': seed, 'error': str(exc)[:1000]}
            if isinstance(exc, native_match.CompileError):
                item['compiler_output'] = str(exc)[:16000]
            if compare_tag:
                item['compare'] = compare_tag
            return item

    def handle_post(self, path: str, body: dict, seat: int) -> tuple[int, dict]:
        if path == '/team':
            return self._handle_team(body, seat)
        if path == '/opening':
            with self.lock:
                self.openings[seat] = {'seat': seat, 'name': self.seat_names[seat], 'ts': _now_iso(), **body}
                receipt = self._next_receipt('open')
                self._save_snapshot()
                return 200, {'ok': True, 'receipt': {'receipt': receipt}, 'team_unread': self._unread(seat)}
        if path == '/note':
            with self.lock:
                self.notes.append({'seat': seat, 'ts': _now_iso(), **body})
                receipt = self._next_receipt('note')
                self._save_snapshot()
                return 200, {'ok': True, 'receipt': {'receipt': receipt}, 'team_unread': self._unread(seat)}
        if path == '/finalize':
            return self._handle_finalize(body, seat)
        if path == '/batch':
            return self._handle_batch(body, seat)
        if path == '/compare':
            return self._handle_compare(body, seat)
        return 404, {'ok': False, 'error': f'unknown path: {path}'}

    def _handle_team(self, body: dict, seat: int) -> tuple[int, dict]:
        action = body.get('action')
        mate = 1 - seat
        if action == 'status':
            with self.lock:
                return 200, {
                    'ok': True, 'team_phase': 'open', 'team_seat': seat,
                    'teammate_seat': mate, 'team_unread': self._unread(seat),
                }
        if action == 'send':
            text = str(body.get('text') or '').strip()
            if not text:
                return 400, {'ok': False, 'error': '消息内容不能为空'}
            with self.lock:
                self._msg_seq += 1
                mid = self._msg_seq
                self.mail.append({
                    'id': mid, 'sender': seat, 'sender_name': self.seat_names[seat],
                    'to': mate, 'text': text, 'ts': _now_iso(),
                })
                self._save_snapshot()
                return 200, {'ok': True, 'message_id': mid, 'team_unread': self._unread(seat)}
        if action == 'inbox':
            with self.lock:
                msgs = [m for m in self.mail if m['to'] == seat]
                if msgs:
                    self.read_cursor[seat] = max(self.read_cursor[seat], msgs[-1]['id'])
                return 200, {'ok': True, 'messages': msgs, 'team_unread': 0}
        if action == 'publish':
            files = body.get('files') or {}
            note = body.get('note') or {}
            try:
                sha, folder = self._store_program(files, f'seat{seat}')
                _, kit = self._compile_and_validate(folder, self.seat_names[seat])
            except native_match.CompileError as exc:
                return 400, {'ok': False, 'error': '编译失败', 'compiler_output': str(exc)[:16000]}
            except ValueError as exc:
                return 400, {'ok': False, 'error': str(exc)}
            with self.lock:
                own_count = sum(1 for v in self.versions if v['owner'] == seat) + 1
                ver = f's{seat}-v{own_count}'
                entry = {
                    'version': ver, 'owner': seat, 'owner_name': self.seat_names[seat],
                    'folder': folder, 'loadout': kit,
                    'mech_name': note.get('mech_name') or '', 'style': note.get('style') or '',
                    'sha256': sha, 'ts': _now_iso(),
                }
                self.versions.append(entry)
                self.version_by_id[ver] = entry
                self._save_snapshot()
                return 200, {'ok': True, 'version': ver, 'team_unread': self._unread(seat)}
        if action == 'versions':
            with self.lock:
                out = [
                    {k: v for k, v in row.items() if k != 'folder'}
                    for row in self.versions
                ]
                return 200, {'ok': True, 'team_seat': seat, 'versions': out, 'team_unread': self._unread(seat)}
        return 400, {'ok': False, 'error': f'未知 action: {action}'}

    def _handle_batch(self, body: dict, seat: int) -> tuple[int, dict]:
        files = body.get('files') or {}
        vs_raw = list(body.get('vs') or [])
        seeds = [int(s) for s in (body.get('seeds') or [1])]
        name = str(body.get('name') or 'Mine')
        teammate_ver = body.get('teammate')
        try:
            sha, folder = self._store_program(files, f'batch-s{seat}')
            for extra in body.get('own') or []:
                self._store_program(extra, f'own-s{seat}')
            if vs_raw == ['all']:
                vs_raw = [row['name'] for row in self._practice_info[:3]]
            if teammate_ver:
                if teammate_ver not in self.version_by_id:
                    raise ValueError(f'找不到队友已发布版本：{teammate_ver}（请先运行 python team.py versions 查看）')
                tv = self.version_by_id[teammate_ver]
                ally = (teammate_ver, tv['folder'], tv['sha256'])
                opp_names = vs_raw
            else:
                if len(vs_raw) < 3:
                    raise ValueError('未指定 --teammate 时，--vs 需给 3 个席位（第 1 个作队友，后 2 个作对手）')
                a_name, a_path = self._resolve_opponent(vs_raw[0])
                ally = (a_name, a_path, None)
                opp_names = vs_raw[1:3]
            if len(opp_names) != 2:
                raise ValueError('需要恰好 2 名对手（如 --vs rush anchor）')
            opps = [(*self._resolve_opponent(o), None) for o in opp_names]
        except ValueError as exc:
            return 400, {'ok': False, 'error': str(exc)}

        # Deduplicate seat display names if repeated (e.g. baseline, baseline-2).
        raw_bots = [(name, folder, sha), ally, opps[0], opps[1]]
        used: dict[str, int] = {}
        bots = []
        for label, p, h in raw_bots:
            used[label] = used.get(label, 0) + 1
            bots.append((label if used[label] == 1 else f'{label}-{used[label]}', p, h))

        with self.lock:
            self._batch_seq += 1
            batch_id = f'b{self._batch_seq}'
            receipt = self._next_receipt('batch')

        matches = [self._run_one_mech(bots, seed, batch_id) for seed in seeds]
        with self.lock:
            self.batches.append({
                'batch': batch_id, 'seat': seat, 'name': self.seat_names[seat],
                'teammate': teammate_ver, 'vs': vs_raw, 'seeds': seeds,
                'ok_count': sum(1 for m in matches if m.get('ok')), 'ts': _now_iso(),
            })
            self._save_snapshot()
            return 200, {
                'ok': True, 'batch': batch_id, 'receipt': {'receipt': receipt},
                'program_sha256': sha, 'matches': matches,
                'next': '可运行 python practice.py --observation "…" --decision "…" 记录结论，或继续迭代。',
                'team_unread': self._unread(seat),
            }

    def _handle_compare(self, body: dict, seat: int) -> tuple[int, dict]:
        variants_in = body.get('variants') or []
        lineups = body.get('lineups') or []
        seeds = [int(s) for s in (body.get('seeds') or [0, 1, 2])]
        head_to_head = bool(body.get('head_to_head', True))
        teammate_ver = body.get('teammate')
        try:
            variants = []
            for v in variants_in:
                sha, folder = self._store_program(v['files'], f'cmp-s{seat}')
                variants.append({'name': v['name'], 'folder': folder, 'program_sha256': sha})
            if teammate_ver:
                if teammate_ver not in self.version_by_id:
                    raise ValueError(f'找不到队友已发布版本：{teammate_ver}')
                tv = self.version_by_id[teammate_ver]
                ally = (teammate_ver, tv['folder'], tv['sha256'])
            else:
                ally = ('baseline', self._practice_by_name['baseline'], None)
        except ValueError as exc:
            return 400, {'ok': False, 'error': str(exc)}

        with self.lock:
            self._batch_seq += 1
            batch_id = f'b{self._batch_seq}'
            receipt = self._next_receipt('cmp')

        matches = []
        for v in variants:
            for l_idx, lineup in enumerate(lineups):
                opp_list = lineup[:2] if len(lineup) >= 2 else (lineup * 2)[:2]
                opps = [(*self._resolve_opponent(o), None) for o in opp_list]
                bots = [(v['name'], v['folder'], v['program_sha256']), ally, opps[0], opps[1]]
                for seed in seeds:
                    tag = {'part': 'lineup', 'lineup': l_idx, 'variants': {'0': v['name']}}
                    matches.append(self._run_one_mech(bots, seed, batch_id, compare_tag=tag))
        if head_to_head:
            for i in range(len(variants)):
                for j in range(i + 1, len(variants)):
                    va, vb = variants[i], variants[j]
                    for blue, orange in ((va, vb), (vb, va)):
                        bots = [
                            (blue['name'], blue['folder'], blue['program_sha256']), ally,
                            (orange['name'], orange['folder'], orange['program_sha256']),
                            (ally[0] + '-2', ally[1], ally[2]),
                        ]
                        for seed in seeds:
                            tag = {'part': 'h2h', 'variants': {'0': blue['name'], '2': orange['name']}}
                            matches.append(self._run_one_mech(bots, seed, batch_id, compare_tag=tag))
        with self.lock:
            self._save_snapshot()
            return 200, {
                'ok': True, 'batch': batch_id, 'receipt': {'receipt': receipt},
                'variants': [{'name': v['name'], 'program_sha256': v['program_sha256']} for v in variants],
                'matches': matches,
                'next': '比较已完成。',
                'team_unread': self._unread(seat),
            }

    def _handle_finalize(self, body: dict, seat: int) -> tuple[int, dict]:
        files = body.get('files') or {}
        try:
            sha, folder = self._store_program(files, f'final-s{seat}')
            self._compile_and_validate(folder, self.seat_names[seat])
        except (ValueError, native_match.CompileError) as exc:
            return 400, {'ok': False, 'error': str(exc)}
        mate = 1 - seat
        with self.lock:
            receipt = self._next_receipt('fin')
            self.finalized[seat] = {
                'seat': seat, 'name': self.seat_names[seat], 'sha256': sha,
                'folder': folder, 'path': str(folder), 'finish': bool(body.get('finish')),
                'ts': _now_iso(),
            }
            if body.get('finish'):
                self._msg_seq += 1
                self.mail.append({
                    'id': self._msg_seq, 'sender': seat, 'sender_name': '系统通知',
                    'to': mate, 'text': f'队友 {self.seat_names[seat]} 已声明最终候选并结束本轮（{sha[:12]}）。',
                    'ts': _now_iso(),
                })
            self._save_snapshot()
            return 200, {
                'ok': True, 'program_sha256': sha, 'receipts': [{'receipt': receipt}],
                'finish': 'finished' if body.get('finish') else '',
                'team_unread': self._unread(seat),
            }

    def dashboard_state(self) -> dict:
        elapsed = max(0.0, time.time() - self.start_epoch)
        rem = max(0.0, self.hard_minutes * 60.0 - elapsed)
        with self.lock:
            return {
                'game': 'mech', 'title': 'AI 机甲大战 · 本地双人组队枢纽',
                'elapsed_minutes': round(elapsed / 60.0, 1),
                'remaining_minutes': round(rem / 60.0, 1),
                'hard_minutes': self.hard_minutes,
                'seats': [{'id': f'seat-{i}', 'name': self.seat_names[i]} for i in range(2)],
                'mail': list(self.mail[-60:]),
                'meeting': [],
                'versions': [{k: v for k, v in row.items() if k != 'folder'} for row in self.versions[-30:]],
                'practices': list(self.batches[-20:]),
                'finalized': {str(k): {kk: vv for kk, vv in v.items() if kk != 'folder'} for k, v in self.finalized.items()},
            }


# ---------------------------------------------------------------------------
# AI Escort Team Hub State
# ---------------------------------------------------------------------------

class EscortTeamHub:
    def __init__(self, state_dir: Path, seat_names: list[str], hard_minutes: float, earliest_minutes: float, start_epoch: float):
        self.game = public_match.ESCORT
        self.state_dir = state_dir
        self.state_dir.mkdir(parents=True, exist_ok=True)
        self.published_dir = state_dir / 'published'
        self.published_dir.mkdir(parents=True, exist_ok=True)
        self.lock = threading.Lock()
        self.seat_names = seat_names[:4]
        self.tokens = {f'escort-slot-{i}': i for i in range(4)}
        self.tokens.update({f'slot{i}': i for i in range(4)})
        self.start_epoch = start_epoch
        self.hard_seconds = hard_minutes * 60.0
        self.earliest_seconds = earliest_minutes * 60.0
        self.mail: list[dict] = []
        self.read_cursor = {i: 0 for i in range(4)}
        self.meeting: list[dict] = []
        self.shared: dict[int, list[dict]] = {i: [] for i in range(4)}  # slot -> [{version, ref, path, why, ts}]
        self.final_pick: dict[int, str] = {}  # slot -> ref
        self.openings: dict[int, dict] = {}
        self.submitted: dict[int, dict] = {}
        self.reviews: dict[int, dict[int, str]] = {i: {} for i in range(4)}
        self.practices: dict[str, dict] = {}
        self._practice_order: list[str] = []
        self._msg_seq = 0
        self._prac_seq = 0
        self._cache = ROOT / 'output/cache/escort'
        self._referee: Path | None = None

    def _ensure_referee(self) -> Path:
        if self._referee is None:
            self._referee = escort_match.build_referee(self.game.root, self._cache)
        return self._referee

    def auth(self, token: str | None) -> int | None:
        if not token:
            return None
        return self.tokens.get(token.strip())

    def _unread(self, slot: int) -> int:
        cur = self.read_cursor[slot]
        return sum(1 for m in self.mail if slot in m['recipients'] and m['id'] > cur)

    def _save_snapshot(self) -> None:
        doc = {
            'game': 'escort', 'updated': _now_iso(),
            'start_epoch': self.start_epoch, 'hard_seconds': self.hard_seconds,
            'earliest_seconds': self.earliest_seconds, 'seats': self.seat_names,
            'mail': self.mail, 'meeting': self.meeting,
            'shared': self.shared, 'final_pick': self.final_pick,
            'submitted': self.submitted, 'openings': self.openings,
            'practices': [self.practices[pid] for pid in self._practice_order[-30:]],
        }
        (self.state_dir / 'hub-state.json').write_text(json.dumps(doc, ensure_ascii=False, indent=2), encoding='utf-8')

    def _compile_code(self, code: str, tag: str) -> tuple[Path, Path]:
        folder = self.published_dir / tag
        folder.mkdir(parents=True, exist_ok=True)
        (folder / 'bot.cpp').write_text(code, encoding='utf-8')
        binary = escort_match.build_seat_worker(folder, self.game.root, self._cache)
        return folder, binary

    def _status_dict(self, slot: int) -> dict:
        elapsed = max(0.0, time.time() - self.start_epoch)
        rem = max(0.0, self.hard_seconds - elapsed)
        can_submit = elapsed >= self.earliest_seconds
        unlock_in = max(0.0, self.earliest_seconds - elapsed)
        return {
            'ok': True, 'slot': slot, 'name': self.seat_names[slot],
            'phase': 'coding', 'phase_label': '本地联调开发',
            'phase_remaining_seconds': round(rem, 1),
            'elapsed_seconds': round(elapsed, 1),
            'elapsed_minutes': round(elapsed / 60.0, 2),
            'remaining_minutes': round(rem / 60.0, 2),
            'hard_minutes': round(self.hard_seconds / 60.0, 2),
            'reminder': f"已用 {elapsed / 60.0:.1f} / {self.hard_seconds / 60.0:g} 分钟，剩余 {rem / 60.0:.1f} 分钟"
                        + (f"（未读邮件 {self._unread(slot)} 封）" if self._unread(slot) else ''),
            'unread_mail': self._unread(slot),
            'in_meeting': False,
            'captain_gate': False,
            'can_submit': can_submit,
            'earliest_submit_elapsed_seconds': self.earliest_seconds,
            'submit_unlock_in_seconds': round(unlock_in, 1),
            'submitted_seats': sorted(self.submitted.keys()),
        }

    def handle_get(self, path: str, slot: int) -> tuple[int, dict]:
        with self.lock:
            if path == '/status':
                return 200, self._status_dict(slot)
            if path == '/mail/inbox':
                msgs = [
                    {'id': m['id'], 'from_slot': m['sender'], 'from': m['sender_name'], 'to': m['to'], 'text': m['text'], 'ts': m['ts']}
                    for m in self.mail if slot in m['recipients']
                ]
                if msgs:
                    self.read_cursor[slot] = max(self.read_cursor[slot], msgs[-1]['id'])
                return 200, {'ok': True, 'slot': slot, 'messages': msgs, 'unread': 0}
            if path == '/meeting/read':
                return 200, {'ok': True, 'messages': list(self.meeting)}
            if path == '/shared/list':
                return 200, {
                    'ok': True,
                    'slots': {
                        f'slot{i}': {
                            'name': self.seat_names[i],
                            'versions': [{'ref': v['ref'], 'version': v['version'], 'why': v['why'], 'ts': v['ts']} for v in self.shared[i]],
                            'final': self.final_pick.get(i),
                        }
                        for i in range(4)
                    },
                }
            if path == '/practice/status':
                recent = [
                    {'practice_ref': pid, 'state': self.practices[pid]['state'],
                     'summary': self.practices[pid].get('summary', ''),
                     'concluded': bool(self.practices[pid].get('conclusion'))}
                    for pid in self._practice_order[-10:]
                ]
                return 200, {'ok': True, 'recent': recent}
            if path == '/review/status':
                done = sorted(self.reviews[slot].keys())
                todo = [i for i in range(4) if i != slot and i not in done]
                return 200, {
                    'ok': True,
                    'reviewed': [{'slot': i, 'name': self.seat_names[i]} for i in done],
                    'pending': [{'slot': i, 'name': self.seat_names[i]} for i in todo],
                }
        return 404, {'ok': False, 'error': f'unknown path: {path}'}

    def _resolve_slot_ref(self, token: str) -> int | None:
        t = token.strip().lower()
        if t.startswith('slot') and t[4:].isdigit():
            s = int(t[4:])
            return s if 0 <= s < 4 else None
        if t.isdigit():
            s = int(t)
            return s if 0 <= s < 4 else None
        for i, name in enumerate(self.seat_names):
            if name.lower() == t:
                return i
        return None

    def _resolve_team_seat_spec(self, spec: str, own_slot: int, own_binary: Path | None, fallback: str) -> tuple[str, Path | str]:
        """Return ('binary', Path) or ('builtin', style)."""
        s = spec.strip()
        if s in ('self', 'me'):
            return ('binary', own_binary) if own_binary else ('builtin', fallback)
        if s in escort_match.BUILTIN_BY_ID:
            return ('builtin', s)
        # Check slot reference like slot0@v2 or slot0@latest or slot0
        if '@' in s:
            who, ver = s.split('@', 1)
            sl = self._resolve_slot_ref(who)
            if sl is not None:
                vers = self.shared[sl]
                if ver == 'latest' and vers:
                    return ('binary', Path(vers[-1]['binary']))
                for item in vers:
                    if item['version'] == ver or item['ref'] == s:
                        return ('binary', Path(item['binary']))
        sl = self._resolve_slot_ref(s)
        if sl is not None and self.shared[sl]:
            return ('binary', Path(self.shared[sl][-1]['binary']))
        return ('builtin', fallback if fallback in escort_match.BUILTIN_BY_ID else 'starter')

    def _run_escort_practice(self, pid: str, slot: int, body: dict, own_binary: Path) -> None:
        try:
            referee = self._ensure_referee()
            mode = body.get('mode', 'squad')
            fallback = body.get('fallback', 'starter')
            if fallback not in escort_match.BUILTIN_BY_ID:
                fallback = 'starter'
            styles = ['starter'] * 12
            workers: dict[int, Path] = {}

            # Team 0 (our squad)
            if mode == 'run':
                target_slot = max(0, min(3, int(body.get('slot', slot))))
                mate_style = body.get('teammates', 'starter')
                if mate_style not in escort_match.BUILTIN_BY_ID:
                    mate_style = 'starter'
                for s in range(4):
                    if s == target_slot:
                        workers[s] = own_binary
                    else:
                        styles[s] = mate_style
            else:
                team_spec = str(body.get('team', 'default')).strip()
                with self.lock:
                    if ':' in team_spec and len(team_spec.split(':')) == 4:
                        parts = team_spec.split(':')
                        for s, tok in enumerate(parts):
                            kind, val = self._resolve_team_seat_spec(tok, slot, own_binary, fallback)
                            if kind == 'binary':
                                workers[s] = val  # type: ignore[assignment]
                            else:
                                styles[s] = str(val)
                    elif team_spec in escort_match.BUILTIN_BY_ID:
                        for s in range(4):
                            styles[s] = team_spec
                    else:
                        # default / shared / final: own slot uses current code (unless team_spec == 'final' and final_pick set),
                        # teammates use their latest shared / finalized version, falling back to `fallback`.
                        for s in range(4):
                            if s == slot and team_spec != 'final':
                                workers[s] = own_binary
                                continue
                            picked = None
                            if team_spec == 'final' and s in self.final_pick:
                                ref = self.final_pick[s]
                                picked = next((v for v in self.shared[s] if v['ref'] == ref), None)
                            if picked is None and self.shared[s]:
                                picked = self.shared[s][-1]
                            if picked is not None:
                                workers[s] = Path(picked['binary'])
                            elif s == slot:
                                workers[s] = own_binary
                            else:
                                styles[s] = fallback

            # Team 1 & Team 2 opponents
            vs_parts = [p.strip() for p in str(body.get('vs', 'tier3_strong,tier4_master')).split(',') if p.strip()]
            opp1 = vs_parts[0] if len(vs_parts) >= 1 and vs_parts[0] in escort_match.BUILTIN_BY_ID else 'tier3_strong'
            opp2 = vs_parts[1] if len(vs_parts) >= 2 and vs_parts[1] in escort_match.BUILTIN_BY_ID else 'tier4_master'
            for s in range(4):
                styles[4 + s] = opp1
                styles[8 + s] = opp2

            seed = int(body.get('seed', 42))
            suite = bool(body.get('suite'))
            all_maps = [m['id'] for m in escort_match.load_maps(self.game.root)]
            if suite:
                # 6 maps x 3 spawn rotations = 18 games (matching the official 18-game suite!)
                runs = [(mid, escort_match.PERMS_6[r], seed + idx)
                        for idx, (mid, r) in enumerate((m, r) for m in all_maps for r in range(3))]
            else:
                mid = str(body.get('map', 'vortex'))
                if mid not in all_maps:
                    mid = all_maps[0]
                seats_raw = [int(x) for x in str(body.get('seats', '0,1,2')).split(',')]
                perm = tuple(seats_raw) if sorted(seats_raw) == [0, 1, 2] else (0, 1, 2)
                runs = [(mid, perm, seed)]

            # Execute matches synchronously inside this worker thread.
            from arena.tournament import _run_escort_one
            game_results = []
            wins = 0
            prog_sum = 0.0
            for mid, perm, s in runs:
                res = asyncio.run(_run_escort_one(referee, workers, styles, mid, perm, s, None, self.game.root))
                places = res.get('places') or [1, 2, 3]
                progs = res.get('progress') or [0.0, 0.0, 0.0]
                wins += int(places[0] == 1)
                prog_sum += float(progs[0])
                game_results.append({
                    'map': mid, 'seed': s, 'seats': list(perm),
                    'place': places[0], 'places': places,
                    'progress': [round(float(x), 1) for x in progs],
                    'winner': res.get('winner'),
                })

            summary_obj = {
                'games': len(runs), 'wins': wins, 'win_rate': round(wins * 100.0 / len(runs), 1),
                'avg_progress': round(prog_sum / len(runs), 1),
                'vs': [opp1, opp2], 'matches': game_results,
            }
            reply = {
                'ok': True, 'practice_ref': pid, 'result': summary_obj,
                'reminder': f'共 {len(runs)} 局：胜 {wins} 局（{summary_obj["win_rate"]}%），场均推车进度 {summary_obj["avg_progress"]}%。',
            }
            with self.lock:
                self.practices[pid].update(state='done', summary=reply['reminder'], reply=reply)
                self._save_snapshot()
        except Exception as exc:
            with self.lock:
                self.practices[pid].update(
                    state='error', summary=str(exc)[:400],
                    reply={'ok': False, 'practice_ref': pid, 'message': str(exc)[:600]},
                )
                self._save_snapshot()

    def handle_post(self, path: str, body: dict, slot: int) -> tuple[int, dict]:
        if path == '/opening/submit':
            with self.lock:
                self.openings[slot] = {'slot': slot, 'name': self.seat_names[slot], 'text': body.get('text', ''), 'ts': _now_iso()}
                self._save_snapshot()
                return 200, {'ok': True, 'unlocked': True, 'unpacked': True, 'message': '开场白已记录'}
        if path == '/mail/send':
            text = str(body.get('text') or '').strip()
            to = str(body.get('to') or 'all').strip()
            if not text:
                return 400, {'ok': False, 'error': '邮件内容不能为空'}
            if to.lower() == 'all':
                recips = [i for i in range(4) if i != slot]
            else:
                target = self._resolve_slot_ref(to)
                if target is None:
                    return 400, {'ok': False, 'error': f'未知收件人：{to}（可用 all / slot0..slot3）'}
                recips = [target]
            with self.lock:
                self._msg_seq += 1
                mid = self._msg_seq
                self.mail.append({
                    'id': mid, 'sender': slot, 'sender_name': self.seat_names[slot],
                    'to': to, 'recipients': recips, 'text': text, 'ts': _now_iso(),
                })
                self._save_snapshot()
                return 200, {'ok': True, 'id': mid, 'to': to, 'recipients': recips}
        if path == '/meeting/say':
            text = str(body.get('text') or '').strip()
            if not text:
                return 400, {'ok': False, 'error': '发言不能为空'}
            with self.lock:
                entry = {'id': len(self.meeting) + 1, 'slot': slot, 'name': self.seat_names[slot], 'text': text, 'ts': _now_iso()}
                self.meeting.append(entry)
                self._save_snapshot()
                return 200, {'ok': True, 'entry': entry}
        if path == '/shared/publish':
            code = str(body.get('code') or '')
            why = str(body.get('why') or '').strip()
            with self.lock:
                ver_num = len(self.shared[slot]) + 1
                ref = f'slot{slot}@v{ver_num}'
            try:
                folder, binary = self._compile_code(code, f'slot{slot}-v{ver_num}')
            except native_match.CompileError as exc:
                return 400, {'ok': False, 'error': f'编译失败：\n{exc}'}
            with self.lock:
                self.shared[slot].append({
                    'version': f'v{ver_num}', 'ref': ref, 'folder': str(folder),
                    'binary': str(binary), 'why': why, 'ts': _now_iso(),
                })
                self._save_snapshot()
                return 200, {'ok': True, 'ref': ref, 'slot': slot, 'version': f'v{ver_num}'}
        if path == '/shared/finalize':
            target = str(body.get('target') or 'latest').strip()
            note = str(body.get('note') or '').strip()
            with self.lock:
                if '@' in target:
                    who, ver = target.split('@', 1)
                    t_slot = self._resolve_slot_ref(who)
                    if t_slot is None:
                        return 400, {'ok': False, 'error': f'未知席位：{who}'}
                    if t_slot != slot and slot != 0:
                        return 403, {'ok': False, 'error': '只有队长（slot0）可以指定其他席位的最终版本'}
                else:
                    t_slot, ver = slot, target
                vers = self.shared[t_slot]
                if not vers:
                    return 400, {'ok': False, 'error': f'slot{t_slot} 还没有上传任何共享版本'}
                chosen = vers[-1] if ver == 'latest' else next((v for v in vers if v['version'] == ver or v['ref'] == target), None)
                if chosen is None:
                    return 400, {'ok': False, 'error': f'找不到版本：{target}'}
                self.final_pick[t_slot] = chosen['ref']
                self._save_snapshot()
                return 200, {'ok': True, 'slot': t_slot, 'final': chosen['ref'], 'note': note}
        if path == '/practice/squad':
            code = str(body.get('code') or '')
            try:
                _, own_binary = self._compile_code(code, f'prac-slot{slot}-{uuid.uuid4().hex[:6]}')
            except native_match.CompileError as exc:
                return 400, {'ok': False, 'error': f'编译失败：\n{exc}'}
            with self.lock:
                self._prac_seq += 1
                pid = f'P{self._prac_seq}'
                self._practice_order.append(pid)
                self.practices[pid] = {
                    'practice_ref': pid, 'slot': slot, 'name': self.seat_names[slot],
                    'state': 'running', 'mode': body.get('mode', 'squad'),
                    'map': body.get('map', 'vortex'), 'suite': bool(body.get('suite')),
                    'ts': _now_iso(), 'summary': '运行中…',
                }
                self._save_snapshot()
            threading.Thread(target=self._run_escort_practice, args=(pid, slot, body, own_binary), daemon=True).start()
            return 200, {'ok': True, 'started': True, 'practice_ref': pid, 'message': f'练习 {pid} 已在后台启动，正在等待结果…'}
        if path == '/practice/result':
            pid = str(body.get('practice_id') or 'last')
            with self.lock:
                if pid == 'last':
                    if not self._practice_order:
                        return 404, {'ok': False, 'error': '还没有练习记录'}
                    pid = self._practice_order[-1]
                rec = self.practices.get(pid)
                if not rec:
                    return 404, {'ok': False, 'error': f'找不到练习 {pid}'}
                return 200, dict(rec)
        if path == '/practice/conclude':
            pid = str(body.get('practice_id') or 'last')
            text = str(body.get('conclusion') or '').strip()
            with self.lock:
                if pid == 'last' and self._practice_order:
                    pid = self._practice_order[-1]
                rec = self.practices.get(pid)
                if not rec:
                    return 404, {'ok': False, 'error': f'找不到练习 {pid}'}
                rec['conclusion'] = text
                self._save_snapshot()
                return 200, {'ok': True, 'ref': pid, 'conclusion': text}
        if path == '/submit':
            code = str(body.get('code') or '')
            note = str(body.get('note') or '').strip()
            elapsed = max(0.0, time.time() - self.start_epoch)
            if elapsed < self.earliest_seconds:
                left = (self.earliest_seconds - elapsed) / 60.0
                return 200, {'ok': False, 'allowed': False, 'message': f'距离最早交卷时间还剩 {left:.1f} 分钟，请继续测试优化。'}
            if code.strip():
                try:
                    folder, binary = self._compile_code(code, f'submit-slot{slot}')
                except native_match.CompileError as exc:
                    return 400, {'ok': False, 'allowed': False, 'error': f'编译失败：\n{exc}'}
            else:
                folder, binary = None, None
            with self.lock:
                self.submitted[slot] = {
                    'slot': slot, 'name': self.seat_names[slot], 'note': note,
                    'folder': str(folder) if folder else '', 'ts': _now_iso(),
                }
                self._msg_seq += 1
                self.mail.append({
                    'id': self._msg_seq, 'sender': slot, 'sender_name': '系统通知',
                    'to': 'all', 'recipients': [i for i in range(4) if i != slot],
                    'text': f'{self.seat_names[slot]}（slot{slot}）已完成交卷：{note or "无说明"}',
                    'ts': _now_iso(),
                })
                self._save_snapshot()
                return 200, {'ok': True, 'allowed': True, 'slot': slot, 'message': '已登记交卷并通知全队', 'submitted_seats': sorted(self.submitted.keys())}
        if path == '/review/submit':
            t_slot = self._resolve_slot_ref(str(body.get('to') or ''))
            text = str(body.get('text') or '').strip()
            if t_slot is None or t_slot == slot:
                return 400, {'ok': False, 'error': '请指定有效的队友 slot 号或名字'}
            with self.lock:
                self.reviews[slot][t_slot] = text
                self._save_snapshot()
                return 200, {'ok': True, 'target_slot': t_slot, 'target_name': self.seat_names[t_slot]}
        return 404, {'ok': False, 'error': f'unknown path: {path}'}

    def dashboard_state(self) -> dict:
        elapsed = max(0.0, time.time() - self.start_epoch)
        rem = max(0.0, self.hard_seconds - elapsed)
        with self.lock:
            versions = [
                {'owner': i, 'owner_name': self.seat_names[i], 'version': v['ref'], 'style': v['why'], 'ts': v['ts']}
                for i in range(4) for v in self.shared[i]
            ]
            return {
                'game': 'escort', 'title': 'AI 推车护送 · 本地四人组队枢纽',
                'elapsed_minutes': round(elapsed / 60.0, 1),
                'remaining_minutes': round(rem / 60.0, 1),
                'hard_minutes': round(self.hard_seconds / 60.0, 1),
                'seats': [{'id': f'slot-{i}', 'name': self.seat_names[i]} for i in range(4)],
                'mail': list(self.mail[-60:]),
                'meeting': list(self.meeting[-60:]),
                'versions': versions[-30:],
                'practices': [
                    {k: v for k, v in self.practices[pid].items() if k != 'reply'}
                    for pid in self._practice_order[-20:]
                ],
                'finalized': {f'slot{k}': v for k, v in self.submitted.items()},
            }


# ---------------------------------------------------------------------------
# Live Observer Dashboard HTML & HTTP Server
# ---------------------------------------------------------------------------

DASHBOARD_HTML = """<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>AI Arena · 本地组队实时监控</title>
<style>
body{margin:0;font-family:"PingFang SC","Microsoft YaHei",system-ui,sans-serif;background:#f5f2e9;color:#23324c}
header{background:#253d58;color:#fff;padding:18px 28px;border-bottom:4px solid #ffd266;display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:12px}
header h1{margin:0;font-size:22px}
.timer{background:#147d6c;padding:6px 14px;border-radius:20px;font-weight:700;font-size:14px}
main{max-width:1200px;margin:20px auto;padding:0 20px 40px;display:grid;grid-template-columns:1fr 1fr;gap:18px}
.card{background:#fff;border:1px solid #e0ded7;border-radius:14px;padding:18px;box-shadow:0 4px 18px #283d5010}
.card h2{margin:0 0 12px;font-size:17px;border-bottom:1px solid #edf0ef;padding-bottom:8px}
.item{background:#f7f9f9;border-radius:8px;padding:10px 12px;margin-bottom:8px;font-size:13px;line-height:1.5;white-space:pre-wrap}
.meta{font-size:11px;color:#6c7e92;margin-bottom:4px}
.empty{color:#8a99a8;font-size:13px}
@media(max-width:820px){main{grid-template-columns:1fr}}
</style></head><body>
<header><h1 id="title">AI Arena 本地组队枢纽</h1><div class="timer" id="timer">连接中…</div></header>
<main>
  <section class="card"><h2>队内邮件</h2><div id="mail" class="empty">暂无邮件</div></section>
  <section class="card"><h2>讨论室 / 会议记录</h2><div id="meeting" class="empty">暂无发言</div></section>
  <section class="card"><h2>共享池 / 已发布版本</h2><div id="versions" class="empty">暂无发布版本</div></section>
  <section class="card"><h2>联调练习与交卷状态</h2><div id="practices" class="empty">暂无记录</div></section>
</main>
<script>
const esc=s=>String(s??'').replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
async function refresh(){
  try{
    const d=await (await fetch('/api/dashboard')).json();
    document.getElementById('title').textContent=d.title;
    document.getElementById('timer').textContent=`已用 ${d.elapsed_minutes} / ${d.hard_minutes} 分钟 · 剩余 ${d.remaining_minutes} 分钟`;
    document.getElementById('mail').innerHTML=d.mail.length?d.mail.slice().reverse().map(m=>
      `<div class="item"><div class="meta">#${esc(m.id)} · ${esc(m.sender_name??('seat '+m.sender))} → ${esc(m.to)} · ${esc(m.ts)}</div>${esc(m.text)}</div>`).join(''):'<div class="empty">暂无邮件</div>';
    document.getElementById('meeting').innerHTML=d.meeting.length?d.meeting.slice().reverse().map(m=>
      `<div class="item"><div class="meta">${esc(m.name)} (slot ${esc(m.slot)}) · ${esc(m.ts)}</div>${esc(m.text)}</div>`).join(''):'<div class="empty">暂无发言（机甲大战仅使用邮件）</div>';
    document.getElementById('versions').innerHTML=d.versions.length?d.versions.slice().reverse().map(v=>
      `<div class="item"><div class="meta">${esc(v.owner_name??('seat '+v.owner))} · <b>${esc(v.version)}</b> · ${esc(v.ts)}</div>${esc(v.mech_name?`「${v.mech_name}」 `:'')}${esc(v.style||'')}</div>`).join(''):'<div class="empty">暂无发布版本</div>';
    const fin=Object.entries(d.finalized||{}).map(([k,v])=>`<div class="item"><div class="meta">已交卷 · ${esc(k)} · ${esc(v.ts)}</div>${esc(v.name||k)} ${esc(v.sha256?v.sha256.slice(0,12):(v.note||''))}</div>`).join('');
    const prac=d.practices.slice().reverse().map(p=>`<div class="item"><div class="meta">${esc(p.practice_ref||p.batch)} · ${esc(p.name||'')} · ${esc(p.state||'done')} · ${esc(p.ts)}</div>${esc(p.summary||(`vs ${(p.vs||[]).join(', ')} (ok: ${p.ok_count})`))}</div>`).join('');
    document.getElementById('practices').innerHTML=(fin+prac)||'<div class="empty">暂无练习或交卷</div>';
  }catch(e){}
}
refresh();setInterval(refresh,3000);
</script></body></html>
"""


def make_handler(hub):
    class HubHandler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send(self, status: int, data, content_type='application/json; charset=utf-8'):
            raw = data if isinstance(data, bytes) else json.dumps(data, ensure_ascii=False).encode('utf-8')
            self.send_response(status)
            self.send_header('Content-Type', content_type)
            self.send_header('Content-Length', str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def _extract_token(self, body: dict | None = None) -> str | None:
            auth = self.headers.get('Authorization', '')
            if auth.lower().startswith('bearer '):
                return auth[7:].strip()
            if body and isinstance(body.get('token'), str):
                return body['token'].strip()
            return None

        def do_GET(self):
            path = urlsplit(self.path).path
            if path == '/':
                return self._send(200, DASHBOARD_HTML.encode('utf-8'), 'text/html; charset=utf-8')
            if path == '/api/dashboard':
                return self._send(200, hub.dashboard_state())
            seat = hub.auth(self._extract_token())
            if seat is None:
                return self._send(401, {'ok': False, 'error': '无效或缺少认证 token'})
            status, payload = hub.handle_get(path, seat)
            self._send(status, payload)

        def do_POST(self):
            path = urlsplit(self.path).path
            length = int(self.headers.get('Content-Length', '0'))
            if length > 32 * 1024 * 1024:
                return self._send(413, {'ok': False, 'error': '请求体过大'})
            raw = self.rfile.read(length) if length else b'{}'
            try:
                body = json.loads(raw.decode('utf-8'))
            except ValueError:
                return self._send(400, {'ok': False, 'error': 'JSON 格式错误'})
            seat = hub.auth(self._extract_token(body))
            if seat is None:
                return self._send(401, {'ok': False, 'error': '无效或缺少认证 token'})
            status, payload = hub.handle_post(path, body, seat)
            self._send(status, payload)

    return HubHandler


def _print_launch_guide(game_id: str, port: int, workspaces: list[dict], hard_minutes: float, earliest_minutes: float) -> None:
    print('=' * 72)
    print(f'AI Arena 本地组队协作枢纽已启动：http://127.0.0.1:{port}/')
    print(f'游戏：{game_id} | 计时：总时长 {hard_minutes:g} 分钟，最早交卷 {earliest_minutes:g} 分钟')
    print('（打开上方网页即可实时围观各 Agent 发邮件、开会、发布版本与合练结果）')
    print('=' * 72)
    if not workspaces:
        if game_id == 'mech':
            print('未指定 --prepare；请为两位 Agent 分别设置环境变量：')
            print(f'  席位 0：MECH_LAB_PRACTICE=127.0.0.1:{port}  MECH_LAB_PRACTICE_TOKEN=seat0')
            print(f'  席位 1：MECH_LAB_PRACTICE=127.0.0.1:{port}  MECH_LAB_PRACTICE_TOKEN=seat1')
        else:
            print('未指定 --prepare；请为四位 Agent 分别设置环境变量：')
            for i in range(4):
                print(f'  席位 {i}：ESCORT_TEAM_SERVICE_URL=http://127.0.0.1:{port}  ESCORT_TEAM_TOKEN=slot{i}  ESCORT_SLOT={i}')
        print('=' * 72)
        return

    print('\n已为每位 Agent 准备好独立工作区（无需配置任何环境变量，直接打开对应目录即可）：\n')
    for row in workspaces:
        if game_id == 'mech':
            print(f"[席位 {row['seat']} · {row['name']}] 打开文件夹：{row['dir']}")
            print('  复制给该 Agent 的一句话：')
            print(
                f"  > 先完整阅读 PROMPT.md、README.md、RULES.md 和 game/rules.json；本地队伍枢纽与倒计时已直接连通，"
                f"请用 python opening.py 说开场白，用 python team.py send / inbox 与队友商量分工与 140 金预算，"
                f"用 python team.py publish 发布版本并用 python practice.py --teammate 合练，按 python clock.py "
                f"倒计时持续优化，最后将最终程序与配装留在 submission/ 并运行 python finalize.py。\n"
            )
        else:
            role = '队长（1号位，控无人机）' if row['slot'] == 0 else f'队员（{row["slot"] + 1}号位）'
            print(f"[Slot {row['slot']} · {role} · {row['name']}] 打开文件夹：{row['dir']}")
            print('  复制给该 Agent 的一句话：')
            print(
                f"  > 先完整阅读 PROMPT.md 和 RULES.md；本地队伍枢纽与倒计时已直接连通，"
                f"请先用 python opening_statement.py 说开场白，用 python team_mail.py / team_meeting.py 与队友沟通战术，"
                f"修改当前目录 bot.cpp 并用 python team_practice.py share / squad 与队友合练，按 python clock.py "
                f"倒计时迭代优化，到最早交卷时间后用 python team_submit.py 登记最终版本。\n"
            )
    print('按 Ctrl+C 停止服务。', flush=True)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description='AI Mech / AI Escort 本地多 Agent 组队沟通与合练枢纽')
    parser.add_argument('--game', choices=('mech', 'escort'), required=True, help='游戏：mech（2人组队）或 escort（4人组队）')
    parser.add_argument('--port', type=int, default=8790, help='本地监听端口（默认 8790）')
    parser.add_argument('--prepare', type=Path, help='自动解压并初始化 2 个（机甲）或 4 个（推车）独立工作区到该目录')
    parser.add_argument('--round', type=int, choices=(1, 2), default=1, help='机甲大战工作区轮次（1 或 2，默认 1）')
    parser.add_argument('--hard-minutes', type=float, help='硬截止总时长（分钟；机甲默认 60，推车默认 80）')
    parser.add_argument('--earliest-minutes', type=float, help='最早可交卷时长（分钟；机甲默认 50，推车默认 60）')
    parser.add_argument('--names', help='逗号分隔的席位显示名（机甲 2 个，如 A,B；推车 4 个，如 队长,2号,3号,4号）')
    parser.add_argument('--state-dir', type=Path, help='枢纽状态与发布版本保存目录（默认与 --prepare 同目录或在 output/team-hub-...）')
    args = parser.parse_args(argv)

    start_epoch = time.time()
    if args.game == 'mech':
        hard = args.hard_minutes if args.hard_minutes is not None else 60.0
        earliest = args.earliest_minutes if args.earliest_minutes is not None else 50.0
        default_names = ['席位0', '席位1']
        seat_count = 2
    else:
        hard = args.hard_minutes if args.hard_minutes is not None else 80.0
        earliest = args.earliest_minutes if args.earliest_minutes is not None else 60.0
        default_names = ['队长(slot0)', '队员1(slot1)', '队员2(slot2)', '队员3(slot3)']
        seat_count = 4

    if args.names:
        parts = [p.strip() for p in args.names.split(',') if p.strip()]
        if len(parts) != seat_count:
            parser.error(f'{args.game} 需要 {seat_count} 个逗号分隔席位名')
        seat_names = parts
    else:
        seat_names = default_names

    stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
    state_dir = (args.state_dir or (args.prepare / '_hub' if args.prepare else ROOT / 'output' / f'team-hub-{args.game}-{stamp}')).expanduser().resolve()

    workspaces: list[dict] = []
    if args.prepare:
        dest = args.prepare.expanduser().resolve()
        if args.game == 'mech':
            workspaces = prepare_mech_workspaces(
                dest, port=args.port, round_num=args.round,
                hard_minutes=hard, earliest_minutes=earliest,
                seat_names=seat_names, start_epoch=start_epoch,
            )
        else:
            workspaces = prepare_escort_workspaces(
                dest, port=args.port,
                hard_minutes=hard, earliest_minutes=earliest,
                seat_names=seat_names, start_epoch=start_epoch,
            )

    hub = (
        MechTeamHub(state_dir, seat_names, hard, earliest, start_epoch)
        if args.game == 'mech'
        else EscortTeamHub(state_dir, seat_names, hard, earliest, start_epoch)
    )
    server = ThreadingHTTPServer(('127.0.0.1', args.port), make_handler(hub))
    _print_launch_guide(args.game, args.port, workspaces, hard, earliest)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print('\n已停止本地组队枢纽。')
    finally:
        server.server_close()
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
