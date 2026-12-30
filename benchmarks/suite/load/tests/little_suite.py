"""The real suite with programs that are made up, for suite_ends_test.py: it starts each as it
starts the real one, and what it starts only waits.

Usage: little_suite.py STAGE FOLDER
"""
import dataclasses
import os
import signal
import sys
import types

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import database  # noqa: E402
import suite  # noqa: E402
import suite_all  # noqa: E402
import suite_check  # noqa: E402
import suite_trace  # noqa: E402

WAITS = '#!%s\nimport time\ntime.sleep(60)\n' % sys.executable
ENDS = '#!%s\nimport time\ntime.sleep(2)\n' % sys.executable
# The real load tool ends when its server does. The one that only waits does not, so that nothing
# but the suite can have ended it.
ASKS = """#!%s
import contextlib, socket, sys, time
port = int(sys.argv[1].rsplit(':', 1)[1])
with contextlib.suppress(OSError):
    while True:
        socket.create_connection(('127.0.0.1', port)).close()
        time.sleep(0.1)
""" % sys.executable
# As much of a server as Shop.listens() asks for.
SERVES = """#!%s
import http.server, socket, sys, threading
class Answers(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(404)
        self.end_headers()
for name in ('--listen-tls', '--listen-h2c', '--listen'):
    port = int(sys.argv[sys.argv.index(name) + 1].split(':')[1])
    if name == '--listen-tls':
        datagrams = socket.socket(type=socket.SOCK_DGRAM)
        datagrams.bind(('127.0.0.1', port))
    server = http.server.ThreadingHTTPServer(('127.0.0.1', port), Answers)
    threading.Thread(target=server.serve_forever).start()
""" % sys.executable
# In the place of conformance.py: databases and a server that it starts as that does.
CONTRACT = """
import signal, subprocess, sys, time
sys.path[:0] = %r
import database, little_suite
signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
little_suite.make_up(sys.argv[-1].rsplit('/', 1)[0])
with database.Databases():
    with subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)', sys.argv[-1]],
                          preexec_fn=database.ends_with_us(signal.SIGKILL)):
        pass
"""


def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8') as f:
        f.write(text)
    os.chmod(path, 0o700)


def programs(folder):
    """The paths of those that a run in this folder has."""
    return {'load': folder + '/load', 'server': folder + '/shop'}


def make_up(folder):
    """The databases that database.py finds and starts wait too, and have nothing to say."""
    os.environ['VTR_BENCH'] = folder
    names = ('debs/usr/lib/postgresql/16/bin/postgres', 'debs/usr/bin/memcached')

    def start(its):
        os.makedirs(its.sockets, exist_ok=True)
        for name, sig in zip(names, (signal.SIGINT, signal.SIGTERM)):
            its.spawn(os.path.basename(name), [os.path.join(folder, name)], sig)
    database.Databases.start, database.Databases.sql = start, lambda its, text: ''
    return names


class Little(suite.Trial):
    """A trial without what asks real programs."""

    def look(self):
        pass

    def warm(self, *_):
        return {'seconds': 0, 'steady': True}


def one_of(folder):
    given = suite.Division(None, suite.one_of_each_core(os.sched_getaffinity(0)))
    return Little(folder + '/out', given, ['vtr'], ['http1'], 1, {}, [])


def main():
    stage, folder = sys.argv[1:]
    here = [sys.executable, os.path.abspath(__file__)]
    for name in make_up(folder):
        put(os.path.join(folder, name), WAITS)
    its = programs(folder)
    put(its['load'], {'end': ENDS, 'asks': ASKS}.get(stage, WAITS))
    put(its['server'], SERVES)
    suite.LOAD = its['load']
    real = suite.program_of('vtr', 'browse', False)
    suite.program_of = lambda *_: dataclasses.replace(real, program=its['server'])
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    if stage == 'all':  # suite_all.py, which runs the suite
        return suite_all.run_it([*here, 'load', folder])
    if stage == 'parts':  # suite_check.py, which runs itself for each server
        suite_check.words_of = lambda *_: [*here, 'load', folder]
        suite_check.bench_of = lambda _: folder
        return suite_check.run_parts(types.SimpleNamespace(folder=folder), ['vtr'], 1)
    if stage == 'trace':  # suite_trace.py's own call of the load tool
        said = types.SimpleNamespace(scenario='browse', connections=1, at_once=1, windows=False,
                                     way='http1')
        trace = types.SimpleNamespace(said=said, path=lambda name: folder + '/' + name,
                                      division=types.SimpleNamespace(tool=[0]))
        shop = types.SimpleNamespace(address=lambda _: [])
        return suite_trace.Trace.load(trace, shop, 'load', 60)
    if stage == 'contract':
        Little.conforms = suite.Suite.conforms
        suite.HERE = folder
        put(folder + '/conformance.py', CONTRACT % [HERE, os.path.join(HERE, '../..')])
    sys.argv[1:] = []
    return suite.main(lambda _: one_of(folder))


if __name__ == '__main__':
    sys.exit(main())
