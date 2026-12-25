"""Starts http3_first (the command given) with a certificate that openssl makes for this run
and asks it with curl over HTTP/3: the reading and a short log, a long log, a very long log
beside the reading on one connection, what is not there, and a client that does not trust
the certificate's authority.

The curl is one built with HTTP/3 (tools/interop/fetch-curl-h3.sh): $VTR_CURL_H3, else
~/.local/opt/curl-8.24.0/bin/curl. Without it, or without openssl, the test is skipped."""
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import run_dir  # noqa: E402

CURL = os.environ.get('VTR_CURL_H3') or os.path.expanduser('~/.local/opt/curl-8.24.0/bin/curl')


def skip(why):
    print('SKIP: ' + why)
    sys.exit(77)


def curl_with_http3():
    if not os.path.exists(CURL):
        return None
    version = subprocess.run([CURL, '--version'], capture_output=True, text=True, check=False)
    return CURL if re.search(r'^Features:.*\bHTTP3\b', version.stdout, re.M) else None


def openssl(*arguments, cwd):
    return subprocess.run(['openssl', *arguments], cwd=cwd, check=True, capture_output=True,
                          text=True).stdout


def make_credentials(where):
    """An authority, a certificate it signs for localhost (the chain file), and the leaf's
    private key as its 32 bytes (the program's KEY)."""
    openssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
            '-keyout', 'authority.key', '-out', 'authority.pem', '-days', '2',
            '-subj', '/CN=station authority', '-addext', 'basicConstraints=critical,CA:true',
            '-addext', 'keyUsage=critical,keyCertSign', cwd=where)
    openssl('req', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
            '-keyout', 'leaf.key', '-out', 'leaf.csr', '-subj', '/CN=localhost', cwd=where)
    (where / 'leaf.ext').write_text('subjectAltName=DNS:localhost\n')
    openssl('x509', '-req', '-in', 'leaf.csr', '-CA', 'authority.pem', '-CAkey',
            'authority.key', '-CAcreateserial', '-days', '1', '-extfile', 'leaf.ext',
            '-out', 'leaf.pem', cwd=where)
    text = openssl('pkey', '-in', 'leaf.key', '-text', '-noout', cwd=where)
    found = re.search(r'priv:\s*\n((?:\s+[0-9a-f:]+\n)+)', text)
    raw = bytes.fromhex(re.sub(r'[\s:]', '', found.group(1)))
    (where / 'leaf.raw').write_bytes((b'\0' * 32 + raw)[-32:])


curl = curl_with_http3()
if curl is None:
    skip('no curl with HTTP/3 at %s (tools/interop/fetch-curl-h3.sh)' % CURL)
if shutil.which('openssl') is None:
    skip('no openssl to make the certificate')
where = pathlib.Path(run_dir.make('http3_first'))
make_credentials(where)
server = subprocess.Popen(sys.argv[1:] + [str(where / 'leaf.pem'), str(where / 'leaf.raw'), '0'],
                          stdout=subprocess.PIPE, text=True)


def ask(*args, trust=True):
    trusted = ['--cacert', str(where / 'authority.pem')] if trust else []
    done = subprocess.run([curl, '-sS', '--http3-only', '--max-time', '20'] + trusted
                          + list(args), capture_output=True, check=False)
    return done.returncode, done.stdout.decode(), done.stderr.decode()


try:
    line = server.stdout.readline()
    if not line.startswith('h3://localhost:'):
        print('the server did not start: %r' % line)
        sys.exit(1)
    base = 'https://localhost:' + line.strip().rsplit(':', 1)[1]
    asked = '%{http_version} %{response_code} %{content_type} %{size_download} bytes\n'

    for path in ('/reading', '/log?rows=3'):
        print(f'GET {path}')
        _, out, _ = ask('-w', '  ' + asked, base + path)
        print('\n'.join('  ' + row if not row.startswith('  ') else row
                        for row in out.rstrip().split('\n')))

    print('GET /log?rows=100000')
    _, out, _ = ask('-w', '\n' + '  ' + asked, base + '/log?rows=100000')
    body, last = out.rstrip().rsplit('\n', 1)
    expected = ''.join('%d,%d.%d\n' % (row, 15 + row % 10, row % 7) for row in range(100000))
    print(last)
    print(f'  every row as written: {"yes" if body == expected else "no"}')

    print('GET /log?rows=1000000 and /reading at once, on one connection')
    _, out, _ = ask('--parallel', '--parallel-max', '2',
                    '-w', '%{urlnum} %{time_total} %{num_connects} %{size_download}\n',
                    '-o', '/dev/null', base + '/log?rows=1000000',
                    '-o', '/dev/null', base + '/reading')
    done = sorted(row.split() for row in out.split('\n') if row)
    log_time, reading_time = float(done[0][1]), float(done[1][1])
    print(f'  the log: {done[0][3]} bytes')
    print(f'  the reading ended first: {"yes" if reading_time < log_time else "no"}')
    print(f'  connections opened: {sum(int(each[2]) for each in done)}')

    for method, path in (('GET', '/log?rows=many'), ('POST', '/reading')):
        print(f'{method} {path}')
        _, out, _ = ask('-X', method, '-w', '  %{response_code} %{header_json}\n',
                        '-o', '/dev/null', base + path)
        status, fields = out.strip().split(' ', 1)
        allowed = json.loads(fields).get('allow')
        allow = ' allow: ' + ', '.join(allowed) if allowed else ''
        print(f'  {status}{allow}')

    print('HEAD /log?rows=1000000')
    _, out, _ = ask('-I', '-o', '/dev/null', '-w', '  ' + asked, base + '/log?rows=1000000')
    print(out.rstrip())

    print('GET /reading, not trusting the authority')
    code, _, err = ask('-o', '/dev/null', base + '/reading', trust=False)
    print(f'  curl exit {code}: {"certificate refused" if code == 60 else err.strip()}')
finally:
    server.kill()
    server.wait()
