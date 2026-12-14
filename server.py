"""Loopback-only UI for running trusted local programs."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import threading
from urllib.parse import parse_qs, urlsplit
import uuid

from arena import ROOT, chain_match, escort_match, mech_match, package, public_match

STATIC_TYPES = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'text/javascript; charset=utf-8',
    '.css': 'text/css; charset=utf-8',
    '.json': 'application/json; charset=utf-8',
    '.svg': 'image/svg+xml',
    '.png': 'image/png',
    '.glb': 'model/gltf-binary',
    '.txt': 'text/plain; charset=utf-8',
}

jobs = {}
match_lock = threading.Lock()
jobs_guard = threading.Lock()
PAGE_SIZE = 20


def job_page(job, page):
    matches = job['matches']
    pages = max(1, (len(matches) + PAGE_SIZE - 1) // PAGE_SIZE)
    page = max(1, min(page, pages))
    start = (page - 1) * PAGE_SIZE
    return {**{key: value for key, value in job.items() if key != 'matches'},
            'matches': matches[start:start + PAGE_SIZE], 'page': page, 'pages': pages}


class Handler(BaseHTTPRequestHandler):
    def allowed(self):
        host = self.headers.get('Host', '')
        expected = {f'127.0.0.1:{self.server.server_port}', f'localhost:{self.server.server_port}'}
        if host not in expected:
            return False
        origin = self.headers.get('Origin')
        return origin is None or origin == f'http://{host}'

    def respond(self, status, data, content_type='application/json; charset=utf-8'):
        if not isinstance(data, bytes):
            data = json.dumps(data, ensure_ascii=False).encode('utf-8')
        self.send_response(status)
        self.send_header('Content-Type', content_type)
        self.send_header('Content-Length', str(len(data)))
        self.send_header('X-Content-Type-Options', 'nosniff')
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if not self.allowed():
            return self.respond(403, {'error': '禁止跨站访问'})
        if urlsplit(self.path).path == '/':
            return self.respond(200, (ROOT / 'index.html').read_bytes(), 'text/html; charset=utf-8')
        url = urlsplit(self.path)
        if url.path in ('/player-package.zip', '/workspace.zip', '/prompt.txt'):
            game_id = parse_qs(url.query).get('game', [public_match.DEFAULT_GAME.id])[0]
            game = public_match.GAMES.get(game_id)
            if game is None:
                return self.respond(404, {'error': '找不到游戏'})
            if url.path == '/player-package.zip':
                return self.respond(200, package.bundle(game), 'application/zip')
            if url.path == '/workspace.zip':
                source = game.root / 'workspace.zip'
                if not source.is_file():
                    return self.respond(404, {'error': '此版本未附测评工作区'})
                return self.respond(200, source.read_bytes(), 'application/zip')
            return self.respond(200, (game.root / 'prompts/PROMPT.md').read_bytes(), 'text/plain; charset=utf-8')
        if self.path == '/api/games':
            return self.respond(200, [game.options() for game in public_match.GAMES.values()])
        if self.path == '/api/roster':
            return self.respond(200, {'roster': public_match.roster(), 'min': public_match.RULES['min_players'],
                                      'max': public_match.RULES['max_players']})
        if url.path.startswith('/assets/'):
            relative = url.path.removeprefix('/assets/')
            game_id, _, game_asset = relative.partition('/')
            game = public_match.GAMES.get(game_id)
            if game is None:
                game = public_match.DEFAULT_GAME
            else:
                relative = game_asset
            directory = game.root / 'assets'
            image = (directory / relative).resolve()
            if image.is_relative_to(directory) and image.suffix == '.png' and image.is_file():
                return self.respond(200, image.read_bytes(), 'image/png')
            return self.respond(404, {'error': '找不到角色图片'})
        if url.path.startswith(('/escort-replay/', '/chain-replay/', '/mech-replay/')):
            prefix, _, asset = url.path[1:].partition('/')
            game = public_match.GAMES.get(prefix.removesuffix('-replay'))
            if game is not None:
                directory = (game.root / 'replay').resolve()
                if game.mode == 'team_mech' and asset.startswith('three/'):
                    directory = (public_match.CHAIN.root / 'replay/three').resolve()
                    asset = asset.removeprefix('three/')
                target = (directory / asset).resolve()
                ctype = STATIC_TYPES.get(target.suffix.lower())
                if ctype and target.is_relative_to(directory) and target.is_file():
                    return self.respond(200, target.read_bytes(), ctype)
            return self.respond(404, {'error': '找不到回放资源'})
        if url.path.startswith('/api/jobs/'):
            try:
                page = int(parse_qs(url.query).get('page', ['1'])[0])
            except ValueError:
                return self.respond(400, {'error': '页码不正确'})
            with jobs_guard:
                job = jobs.get(url.path.removeprefix('/api/jobs/'))
                result = job_page(job, page) if job else None
            return self.respond(200 if result else 404, result or {'error': '任务不存在'})
        if url.path.startswith('/output/'):
            directory = (ROOT / 'output').resolve()
            path = (directory / url.path.removeprefix('/output/')).resolve()
            if path.is_relative_to(directory) and path.suffix in ('.html', '.json') and path.is_file():
                ctype = 'text/html; charset=utf-8' if path.suffix == '.html' else 'application/json; charset=utf-8'
                return self.respond(200, path.read_bytes(), ctype)
        self.respond(404, {'error': '找不到页面'})

    def do_POST(self):
        if not self.allowed() or self.headers.get('Origin') != f"http://{self.headers.get('Host')}":
            return self.respond(403, {'error': '禁止跨站操作'})
        if self.path != '/api/jobs' or self.headers.get('Content-Type') != 'application/json':
            return self.respond(404, {'error': '找不到操作'})
        try:
            length = int(self.headers.get('Content-Length', '0'))
            if not 0 < length <= 65536:
                raise ValueError('请求大小不正确')
            data = json.loads(self.rfile.read(length))
            game = public_match.GAMES.get(data.get('game', public_match.DEFAULT_GAME.id))
            if game is None:
                raise ValueError('请选择有效的游戏')
            games, seed = data['games'], data['seed']
            if type(games) is not int or not 1 <= games <= 100000 or type(seed) is not int or seed < 0 or seed + games - 1 > 2**31 - 1:
                raise ValueError('场数或种子不正确')
            if game.mode == 'team_escort':
                lineup = escort_match.resolve_lineup(
                    game, data['teams'], bot_folder=data.get('bot'), team_names=data.get('team_names')
                )
                map_id = data.get('map', 'all')
                valid_maps = {'all', *(m['id'] for m in escort_match.load_maps(game.root))}
                if map_id not in valid_maps:
                    raise ValueError('请选择有效的地图')
                bots = character = None
            else:
                bot, character = data.get('bot'), data.get('character')
                if character is not None and (bot is None or character not in game.characters):
                    raise ValueError('请选择有效的小人形象')
                bots = public_match.select(bot, data['opponents'], game=game)
                map_id = data.get('map', 'all')
                if game.mode == 'chain':
                    chain_match.schedule(game.root, map_id)
                elif game.mode == 'team_mech':
                    mech_match.schedule(game.root, map_id, seed, games)
                    mech_match.loadouts(bots, game.rules)
        except (AttributeError, KeyError, TypeError, ValueError, OSError) as exc:
            return self.respond(400, {'error': str(exc)})
        if not match_lock.acquire(blocking=False):
            return self.respond(409, {'error': '已有对战正在进行，请等待完成'})
        job_id = uuid.uuid4().hex
        with jobs_guard:
            jobs[job_id] = {'status': 'running', 'mode': game.mode, 'game': game.id, 'game_title': game.title,
                            'games': games, 'completed': 0, 'matches': [], 'totals': []}

        def run():
            def progress(state):
                with jobs_guard:
                    jobs[job_id].update(state)

            def on_match(match):
                with jobs_guard:
                    jobs[job_id]['matches'].append(match)

            try:
                if game.mode == 'team_escort':
                    escort_match.play(lineup, games, seed, progress, on_match, game=game, map_id=map_id)
                else:
                    public_match.play(bots, games, seed, progress, on_match, game=game, character=character, map_id=map_id)
            except (Exception, SystemExit) as exc:
                with jobs_guard:
                    jobs[job_id].update(status='error', error=str(exc))
            finally:
                match_lock.release()

        threading.Thread(target=run, daemon=True).start()
        self.respond(202, {'id': job_id})


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', type=int, default=8786)
    args = parser.parse_args()
    server = ThreadingHTTPServer(('127.0.0.1', args.port), Handler)
    print(f'Open http://127.0.0.1:{server.server_port}', flush=True)
    server.serve_forever()
