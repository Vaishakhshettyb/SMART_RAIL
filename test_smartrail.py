import datetime, os
from serve import Engine, command, parse, build, ROOT
build()
path = 'data/test.json'
if os.path.exists(os.path.join(ROOT, path)): os.remove(os.path.join(ROOT, path))
e = Engine(path)
def post(p, **b): return e.ask(command('/api/' + p, b))
def state(): return e.ask('STATE')['bookings']

assert e.ask('HEAP 5 2 9 1')['popped'] == [1, 2, 5, 9]
g = post('graph', graph=0, nodes=5, edges=[[0, 1, 4], [0, 2, 1], [2, 1, 2], [1, 3, 5]])
assert g['components'] == 2 and sorted(g['largest']) == [0, 1, 2, 3]
assert post('route', graph=0, **{'from': 0, 'to': 3}) == {'distance': 8, 'path': [0, 2, 1, 3], 'cumulative': [0, 1, 3, 8]}
assert sorted(post('bfs', graph=0, **{'from': 0})['order']) == [0, 1, 2, 3]
assert 'error' in post('route', graph=0, **{'from': 0, 'to': 4})
assert 'error' in post('route', graph=1, **{'from': 0, 'to': 1})
day = str(datetime.date.today() + datetime.timedelta(1))
def book(n): return post('book', train=0, date=day, count=n, name='Test', phone='9876543210', **{'from': 'MYS', 'to': 'SBC'})['pnr']
a, b, c = book(4), book(2), book(1)
assert len({a, b, c}) == 3
assert [(x['status'], x['position']) for x in state()] == [('CONFIRMED', 0), ('WAITING', 1), ('WAITING', 2)]
post('cancel', pnr=a)
assert [x['status'] for x in state()] == ['CANCELLED', 'CONFIRMED', 'CONFIRMED']
def rejected(f):
    try: f()
    except ValueError: return True
    return False
for bad in ('{', '[1]', '{"a": NaN}', '{"a": Infinity}'):
    assert rejected(lambda: parse(bad)), bad
for w in (-1, float('nan'), float('inf'), '4', True):
    assert rejected(lambda: post('graph', graph=0, nodes=2, edges=[[0, 1, w]])), w
assert rejected(lambda: post('graph', graph=0, nodes=0, edges=[]))
assert rejected(lambda: post('graph', graph=0, nodes=2, edges=[[0, 5, 1]]))
for w in ('nan', 'inf', '-1'):  # the engine rejects these even without Python
    assert 'error' in e.ask('GRAPH 0 2 1\n0 1 ' + w), w
for line in ('BOOK 0 2027-02-30 MYS SBC 1 9876543210 A', 'BOOK 0 %s MYS SBC 1 98765 A' % day,
             'BOOK 0 %s SBC MYS 1 9876543210 A' % day, 'BOOK 0 %s MYS SBC 9 9876543210 A' % day,
             'BOOK 0 %s MYS SBC 1 9876543210 %s' % (day, 'x' * 2000), 'CANCEL SR00000000', 'nonsense'):
    assert 'error' in e.ask(line), line[:60]
assert 'error' in post('cancel', pnr=a)  # already cancelled
assert e.ask('QUEUE 3 1 2')['dequeued'] == [3, 1, 2]
# cancelling a blocking group lets the next one through
day = str(datetime.date.today() + datetime.timedelta(2))
x, y, z = book(4), book(3), book(1)
assert state()[-1]['status'] == 'WAITING'
post('cancel', pnr=y)
assert state()[-1]['status'] == 'CONFIRMED'
assert len({book(1) for _ in range(300)}) == 300
# equal-length paths
post('graph', graph=0, nodes=4, edges=[[0, 1, 1], [1, 3, 1], [0, 2, 1], [2, 3, 1]])
r = post('route', graph=0, **{'from': 0, 'to': 3})
assert r['distance'] == 2 and r['path'] in ([0, 1, 3], [0, 2, 3])
# large graph and capacity growth
N = 200_000
assert post('graph', graph=0, nodes=N, edges=[[i, i + 1, 1] for i in range(N - 1)])['components'] == 1
assert e.ask('STATS 0') == {'vertices': N, 'capacity': 262144, 'edges': N - 1}
assert post('route', graph=0, **{'from': 0, 'to': N - 1})['distance'] == N - 1
assert len(post('bfs', graph=0, **{'from': 0})['order']) == N
before = state(); e.close(); e = Engine(path)
assert state() == before
e.close(); os.remove(os.path.join(ROOT, path))

# through the real HTTP server, including a restart
import json, subprocess, sys, time, urllib.request, urllib.error
env = dict(os.environ, SMARTRAIL_DATA=path, SMARTRAIL_PORT='8765')
def start():
    s = subprocess.Popen([sys.executable, 'serve.py'], cwd=ROOT, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(100):
        try:
            call('/api/bookings'); return s
        except OSError:
            time.sleep(0.1)
    s.kill(); raise AssertionError('server did not start')
def call(url, raw=None):
    req = urllib.request.Request('http://localhost:8765' + url, raw, {'Content-Type': 'application/json'})
    try:
        with urllib.request.urlopen(req, timeout=10) as r: return r.status, json.load(r)
    except urllib.error.HTTPError as err:
        return err.code, json.load(err)
server = start()
try:
    for raw in (b'{', b'[]', b'{"train":NaN}', b'{}'):
        code, body = call('/api/book', raw); assert code == 400 and 'error' in body, raw
    good = dict(train=0, date=day, count=1, name='Asha', phone='9876543210', **{'from': 'MYS', 'to': 'SBC'})
    code, made = call('/api/book', json.dumps(good).encode()); assert code == 200
    server.kill(); server.wait(); server = start()
    assert call('/api/bookings')[1]['bookings'][0]['pnr'] == made['pnr']
    assert call('/api/waitlist') == (200, [])
finally:
    server.kill(); server.wait()
    os.remove(os.path.join(ROOT, path))
print('All tests passed')
