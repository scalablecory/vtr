"""Starts http2_first (the command given) and asks it with curl, over HTTP/2 and HTTP/1.1:
the reading and a short log, one log by both versions, a large log beside the reading on
one connection, what is not there, and an HTTP/1.1 client at the HTTP/2 port."""
import json
import subprocess
import sys

server = subprocess.Popen(sys.argv[1:] + ['0', '0'], stdout=subprocess.PIPE, text=True)


def curl(*args):
    done = subprocess.run(['curl', '-s', '--max-time', '20'] + list(args),
                          capture_output=True, text=True, check=False)
    return done.returncode, done.stdout


try:
    words = server.stdout.readline().split()
    h2 = 'http://127.0.0.1:' + words[0].rsplit(':', 1)[1]
    h1 = 'http://127.0.0.1:' + words[1].rsplit(':', 1)[1]
    asked = '%{http_version} %{response_code} %{content_type} %{size_download} bytes\n'

    for path in ('/reading', '/log?rows=3'):
        print(f'HTTP/2 GET {path}')
        _, out = curl('--http2-prior-knowledge', '-w', '  ' + asked, h2 + path)
        print('\n'.join('  ' + line if not line.startswith('  ') else line
                        for line in out.rstrip().split('\n')))

    print('GET /log?rows=100000, by each version')
    bodies = []
    for flag, base in (('--http2-prior-knowledge', h2), ('--http1.1', h1)):
        _, out = curl(flag, '-w', '\n' + '  ' + asked, base + '/log?rows=100000')
        body, line = out.rstrip().rsplit('\n', 1)
        bodies.append(body)
        print(line)
    print(f'  the same bytes: {"yes" if bodies[0] == bodies[1] else "no"}')

    print('GET /log?rows=1000000 and /reading at once, on one HTTP/2 connection')
    _, out = curl('--http2-prior-knowledge', '--parallel', '--parallel-max', '2',
                  '-w', '%{urlnum} %{time_total} %{num_connects}\n',
                  '-o', '/dev/null', h2 + '/log?rows=1000000', '-o', '/dev/null', h2 + '/reading')
    done = sorted(line.split() for line in out.split('\n') if line)
    log_time, reading_time = float(done[0][1]), float(done[1][1])
    connections = sum(int(each[2]) for each in done)
    print(f'  the reading ended first: {"yes" if reading_time < log_time else "no"}')
    print(f'  connections opened: {connections}')

    for method, path in (('GET', '/log?rows=many'), ('POST', '/reading')):
        print(f'HTTP/2 {method} {path}')
        _, out = curl('--http2-prior-knowledge', '-X', method, '-w',
                      '  %{response_code} %{header_json}\n', '-o', '/dev/null', h2 + path)
        status, fields = out.strip().split(' ', 1)
        allowed = json.loads(fields).get('allow')
        allow = ' allow: ' + ', '.join(allowed) if allowed else ''
        print(f'  {status}{allow}')

    print('HTTP/1.1 GET /reading at the HTTP/2 port')
    code, out = curl('--http1.1', '-w', '%{response_code}', '-o', '/dev/null', h2 + '/reading')
    print(f'  curl exit {code}, status {out or "none"}')
finally:
    server.kill()
    server.wait()
