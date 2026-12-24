
"""HTTP bridge only. Every algorithm and booking rule runs in the C engine."""
import gzip
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
import threading
import time
import urllib.request
import urllib.error
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.abspath(__file__))
EXE = os.path.join(ROOT, 'smartrail.exe' if os.name == 'nt' else 'smartrail')
KEY = os.environ.get('MAPTILER_KEY', '')
ALLOWED_ORIGINS = {
    x.strip().rstrip('/')
    for x in os.environ.get('ALLOWED_ORIGINS', '*').split(',')
    if x.strip()
}


CACHE_DIR = os.path.join(ROOT, 'data', 'overpass-cache')
CACHE_TTL = 7 * 24 * 3600  # railway tracks rarely change
CACHE_MAX = 5
CACHE_LOCK = threading.Lock()  # only one visitor downloads from Overpass
MEMORY = {}  # key -> (saved time, gzipped JSON)


def cache_get(key):
    """Return (saved time, gzipped JSON) or None."""
    if key not in MEMORY:
        path = os.path.join(CACHE_DIR, key + '.json.gz')
        try:
            with open(path, 'rb') as f:
                MEMORY[key] = (os.path.getmtime(path), f.read())
        except OSError:
            return None
    return MEMORY[key]


def cache_put(key, packed):
    if key not in MEMORY and len(MEMORY) >= CACHE_MAX:
        MEMORY.pop(min(MEMORY, key=lambda k: MEMORY[k][0]))
    MEMORY[key] = (time.time(), packed)
    try:
        os.makedirs(CACHE_DIR, exist_ok=True)
        path = os.path.join(CACHE_DIR, key + '.json.gz')
        with open(path + '.tmp', 'wb') as f:
            f.write(packed)
        os.replace(path + '.tmp', path)
        files = sorted(
            (os.path.join(CACHE_DIR, x) for x in os.listdir(CACHE_DIR)),
            key=os.path.getmtime
        )
        for old in files[:-CACHE_MAX]:
            os.remove(old)
    except OSError as e:
        print('Could not save railway cache:', e, flush=True)


class Engine:
    """One persistent C process; a lock sends it one request at a time."""

    def __init__(self, data='data/bookings.json'):
        self.data, self.proc, self.lock = data, None, threading.Lock()

    def ask(self, text):
        with self.lock:
            if not self.proc or self.proc.poll() is not None:
                self.proc = subprocess.Popen(
                    [EXE, self.data],
                    cwd=ROOT,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    encoding='utf-8'
                )

            self.proc.stdin.write(text + '\n')
            self.proc.stdin.flush()
            line = self.proc.stdout.readline()

            if not line:
                raise RuntimeError('C engine stopped; see the terminal')

            try:
                return json.loads(line)
            except ValueError:
                self.proc.kill()
                raise RuntimeError('Bad reply from C engine')

    def close(self):
        if self.proc:
            self.proc.stdin.close()
            self.proc.wait()


def field(body, name, pattern):
    value = str(body.get(name, ''))
    if not re.fullmatch(pattern, value):
        raise ValueError('Invalid ' + name)
    return value


def whole(v, high=2_000_000):
    if type(v) is not int or not 0 <= v <= high:
        raise ValueError('Expected a whole number from 0 to %d' % high)
    return v


def weight(v):
    if type(v) not in (int, float) or not math.isfinite(v) or not 0 <= v <= 1e9:
        raise ValueError('Distances must be finite and not negative')
    return v


def no_constant(name):
    raise ValueError('Invalid JSON number: ' + name)


def parse(raw):
    try:
        body = json.loads(raw, parse_constant=no_constant)
    except (ValueError, RecursionError) as e:
        raise ValueError('Invalid JSON: %s' % e)

    if not isinstance(body, dict):
        raise ValueError('Request body must be a JSON object')

    return body


def command(path, b):
    """Turn a JSON request into one engine command."""
    slot = lambda: str(whole(b['graph'], 1))

    if path == '/api/graph':
        nodes = whole(b['nodes'])

        if not nodes or not isinstance(b['edges'], list):
            raise ValueError('Graph is empty or malformed')

        edges = []

        for edge in b['edges']:
            if not isinstance(edge, list) or len(edge) != 3:
                raise ValueError('Each edge must be [from, to, distance]')

            a, z, w = edge

            if whole(a) >= nodes or whole(z) >= nodes:
                raise ValueError('Unknown station in edge')

            edges.append('%d %d %.6f' % (a, z, weight(w)))

        return '\n'.join(
            ['GRAPH %s %d %d' % (slot(), nodes, len(edges))] + edges
        )

    if path == '/api/route':
        return 'ROUTE %s %d %d' % (
            slot(), whole(b['from']), whole(b['to'])
        )

    if path == '/api/bfs':
        return 'BFS %s %d' % (slot(), whole(b['from']))

    if path == '/api/book':
        name = b.get('name')
        name = name.strip() if isinstance(name, str) else ''

        if (
            not 0 < len(name) <= 60
            or not name.isprintable()
            or '"' in name
            or '\\' in name
        ):
            raise ValueError(
                'Enter a name of 1 to 60 characters without quotes or backslashes'
            )

        return 'BOOK %d %s %s %s %d %s %s' % (
            whole(b['train'], 4),
            field(b, 'date', r'\d{4}-\d\d-\d\d'),
            field(b, 'from', '[A-Z]{2,5}'),
            field(b, 'to', '[A-Z]{2,5}'),
            whole(b['count'], 100),
            field(b, 'phone', r'\d{10}'),
            name
        )

    if path == '/api/cancel':
        return 'CANCEL ' + field(b, 'pnr', r'SR\d{8}')

    if path == '/api/demo':
        return 'DEMO ' + field(b, 'action', 'add|remove')

    raise LookupError


engine = Engine(os.environ.get('SMARTRAIL_DATA', 'data/bookings.json'))


class Handler(BaseHTTPRequestHandler):

    def accepts_gzip(self):
        return 'gzip' in self.headers.get('Accept-Encoding', '')

    def reply(self, code, body, kind='application/json', packed=False):
        if packed:  # body is already gzipped bytes
            data = body if self.accepts_gzip() else gzip.decompress(body)
        else:
            data = body.encode() if isinstance(body, str) else json.dumps(body).encode()
            if len(data) > 1024 and self.accepts_gzip():
                data, packed = gzip.compress(data, 5), True

        self.send_response(code)

        origin = self.headers.get('Origin', '').rstrip('/')

        if '*' in ALLOWED_ORIGINS:
            self.send_header('Access-Control-Allow-Origin', '*')
        elif origin and origin in ALLOWED_ORIGINS:
            self.send_header('Access-Control-Allow-Origin', origin)
            self.send_header('Vary', 'Origin')

        self.send_header(
            'Access-Control-Allow-Methods',
            'GET, POST, OPTIONS'
        )
        self.send_header(
            'Access-Control-Allow-Headers',
            'Content-Type'
        )
        self.send_header('Content-Type', kind + '; charset=utf-8')
        if packed and self.accepts_gzip():
            self.send_header('Content-Encoding', 'gzip')
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()

        if data:
            self.wfile.write(data)

    def run(self, make):
        try:
            result = engine.ask(make())

            if 'bookings' in result and self.path == '/api/waitlist':
                result = [
                    x for x in result['bookings']
                    if x['status'] == 'WAITING'
                ]

            self.reply(400 if 'error' in result else 200, result)

        except LookupError as e:
            self.reply(
                404 if not e.args else 400,
                {'error': 'Not found or missing field'}
            )

        except (ValueError, TypeError, ArithmeticError) as e:
            self.reply(400, {'error': str(e)})

        except (OSError, RuntimeError) as e:
            self.reply(500, {'error': str(e)})

    def proxy_overpass(self, raw):
        """Try multiple Overpass servers if one is unavailable."""

        try:
            form = urllib.parse.parse_qs(
                raw.decode('utf-8'),
                keep_blank_values=True
            )

            query = form.get('data', [''])[0]

            if not query or len(query) > 1_000_000:
                return self.reply(400, {'error': 'Invalid Overpass query'})

            if '[out:json]' not in query:
                return self.reply(400, {'error': 'Invalid Overpass query format'})

            key = hashlib.sha256(query.encode('utf-8')).hexdigest()

            with CACHE_LOCK:
                return self.fetch_overpass(query, key)

        except (UnicodeDecodeError, ValueError) as e:
            return self.reply(
                400,
                {'error': 'Invalid Overpass request', 'details': str(e)}
            )

    def fetch_overpass(self, query, key):
            saved = cache_get(key)

            if saved and time.time() - saved[0] < CACHE_TTL:
                return self.reply(200, saved[1], packed=True)

            payload = urllib.parse.urlencode(
                {'data': query}
            ).encode('utf-8')

            servers = [
                'https://overpass-api.de/api/interpreter',
                'https://overpass.private.coffee/api/interpreter',
                'https://maps.mail.ru/osm/tools/overpass/api/interpreter'
            ]

            errors = []

            for server in servers:
                try:
                    request = urllib.request.Request(
                        server,
                        data=payload,
                        headers={
                            'Content-Type': 'application/x-www-form-urlencoded',
                            'User-Agent': 'SmartRail/1.0 railway route planner'
                        },
                        method='POST'
                    )

                    with urllib.request.urlopen(request, timeout=120) as response:
                        result = response.read(60_000_000)

                        # Confirm that the response contains valid JSON.
                        parsed = json.loads(result)

                        # Overpass reports timeouts as HTTP 200 + "remark".
                        if not parsed.get('elements') or parsed.get('remark'):
                            raise ValueError('incomplete data from server')

                        print(
                            'Railway data loaded from:',
                            server,
                            flush=True
                        )

                        packed = gzip.compress(result, 6)
                        cache_put(key, packed)
                        return self.reply(200, packed, packed=True)

                except urllib.error.HTTPError as e:
                    details = e.read().decode(
                        'utf-8', errors='replace'
                    )[:1000]

                    errors.append(
                        '%s returned HTTP %s: %s'
                        % (server, e.code, details)
                    )

                    # Try another server for rate limits and server errors.
                    if 400 <= e.code < 500 and e.code != 429:
                        return self.reply(
                            e.code,
                            {
                                'error': 'Overpass rejected the query',
                                'details': details
                            }
                        )

                    print(
                        'Overpass server failed:',
                        server,
                        e.code,
                        flush=True
                    )

                except (
                    urllib.error.URLError,
                    TimeoutError,
                    OSError,
                    ValueError
                ) as e:
                    errors.append('%s: %s' % (server, str(e)))

                    print(
                        'Overpass connection failed:',
                        server,
                        str(e),
                        flush=True
                    )

            if saved:  # old data is better than none
                return self.reply(200, saved[1], packed=True)

            return self.reply(
                502,
                {
                    'error': 'All Overpass servers are currently unavailable',
                    'details': errors
                }
            )

    def do_OPTIONS(self):
        self.reply(204, '')

    def do_GET(self):
        if self.path in ('/api/bookings', '/api/waitlist'):
            return self.run(lambda: 'STATE')

        if self.path.split('?')[0] not in ('/', '/smartrail.html'):
            return self.reply(404, {'error': 'Not found'})

        script = '<head><script>window.MAPTILER_KEY=%s</script>' % (
            json.dumps(KEY).replace('<', '\\u003c')
        )

        with open(
            os.path.join(ROOT, 'smartrail.html'),
            encoding='utf-8'
        ) as f:
            self.reply(
                200,
                f.read().replace('<head>', script, 1),
                'text/html'
            )

    def do_POST(self):
        try:
            size = int(self.headers.get('Content-Length', 0))
        except ValueError:
            size = -1

        content_type = (
            self.headers.get('Content-Type', '')
            .split(';', 1)[0]
            .strip()
            .lower()
        )

        if not 0 <= size <= 60_000_000:
            return self.reply(400, {'error': 'Bad request'})

        raw = self.rfile.read(size)

        # Overpass railway data proxy
        if self.path == '/api/overpass':
            if content_type != 'application/x-www-form-urlencoded':
                return self.reply(400, {'error': 'Bad request content type'})

            return self.proxy_overpass(raw)

        # Existing C-engine API endpoints
        if content_type != 'application/json':
            return self.reply(400, {'error': 'Bad request'})

        self.run(lambda: command(self.path, parse(raw)))


def build():
    """Compile the engine when it is missing or older than its source."""
    source = os.path.join(ROOT, 'smartrail.c')

    if (
        os.path.exists(EXE)
        and os.path.getmtime(EXE) >= os.path.getmtime(source)
    ):
        return

    args = (
        ['-std=c11', '-O2']
        + (['-static'] if os.name == 'nt' else [])
        + ['smartrail.c', '-o', os.path.basename(EXE)]
    )

    how = 'gcc ' + ' '.join(args)

    if not shutil.which('gcc'):
        sys.exit(
            'C engine is missing or outdated and GCC was not found. '
            'Compile it with:  ' + how
        )

    print('Compiling:', how)

    if subprocess.run(['gcc'] + args, cwd=ROOT).returncode:
        sys.exit('Compilation failed.')


if __name__ == '__main__':
    build()

    os.makedirs(os.path.join(ROOT, 'data'), exist_ok=True)

    data_path = os.environ.get(
        'SMARTRAIL_DATA',
        'data/bookings.json'
    )

    os.makedirs(
        os.path.dirname(os.path.abspath(data_path)),
        exist_ok=True
    )

    if not KEY:
        print('MAPTILER_KEY is not set: the satellite map will not load.')

    port = int(
        os.environ.get(
            'PORT',
            os.environ.get('SMARTRAIL_PORT', '8000')
        )
    )

    print(
        'SmartRail listening on 0.0.0.0:%d' % port,
        flush=True
    )

    server = ThreadingHTTPServer(
        ('0.0.0.0', port),
        Handler
    )

    server.daemon_threads = True
    server.serve_forever()
