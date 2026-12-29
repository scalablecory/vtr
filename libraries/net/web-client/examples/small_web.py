"""A web for the examples: this machine alone, with names, http and https, and an authority that
the system there trusts (its file is replaced). No query and no byte leaves it, nothing outside it
changes, and it needs no rights (dns's small_network.py). A Windows program has the same web
inside it, from a file that this writes.

The https servers are Python's ssl module, which is OpenSSL, with certificates that openssl makes
for this run, valid from now for a day. tls-connect's example has its mail server from here."""
import http.server
import os
import pathlib
import socketserver
import ssl
import subprocess
import sys
import threading

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path[:0] = [str(ROOT / 'tools/netns'), str(ROOT / 'libraries/net/dns/examples')]
import netns  # noqa: E402
import run_dir  # noqa: E402
import small_network  # noqa: E402

AUTHORITIES = '/etc/ssl/certs/ca-certificates.crt'
PORTS = {'http': 80, 'https': 443, 'imaps': 993, 'domain-s': 853}
_where = None  # the directory of the certificates, in which the examples run


def _openssl(*arguments):
    subprocess.run(['openssl', *arguments], cwd=_where, check=True, capture_output=True)


def _authority(name):
    _openssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
             '-keyout', f'{name}.key', '-out', f'{name}.pem', '-days', '2',
             '-subj', f'/CN=example {name}', '-addext', 'basicConstraints=critical,CA:true',
             '-addext', 'keyUsage=critical,keyCertSign')


def _certificate(host):
    """Makes HOST.pem and HOST.key: a certificate of the authority that the system trusts, or of
    the other one for a name that begins with 'false.' or 'our.'."""
    issuer = 'ours' if host.startswith(('false.', 'our.')) else 'authority'
    (_where / f'{host}.ext').write_text(f'subjectAltName=DNS:{host}\n')
    _openssl('req', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
             '-keyout', f'{host}.key', '-out', f'{host}.csr', '-subj', f'/CN={host}')
    _openssl('x509', '-req', '-in', f'{host}.csr', '-CA', f'{issuer}.pem', '-CAkey',
             f'{issuer}.key', '-CAcreateserial', '-days', '1', '-extfile', f'{host}.ext',
             '-out', f'{host}.pem')


def _context(host, tickets):
    """The server's side of TLS 1.3 for `host`."""
    _certificate(host)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.num_tickets = tickets
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(_where / f'{host}.pem', _where / f'{host}.key')
    return context


NO_PAGE = (404, {}, b'there is no such page\n')


def _web_handler(pages):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        disable_nagle_algorithm = True
        wbufsize = -1  # head and body go out in one write, so that they arrive in one read

        def do_GET(self):
            status, fields, body = pages.get(self.path, NO_PAGE)
            self.send_response(status)
            for name, value in fields.items():
                self.send_header(name, value)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            self.rfile.read(int(self.headers['Content-Length']))
            self.do_GET()

        def log_message(self, *_):
            pass
    return Handler


def _line_handler(talk):
    class Handler(socketserver.StreamRequestHandler):
        def handle(self):
            talk(self.rfile, self.wfile)
            self.connection.unwrap()  # its goodbye
    return Handler


class _Server(http.server.ThreadingHTTPServer):
    def handle_error(self, *_):
        pass  # a client that hangs up


def _for_windows():
    return sys.argv[1].endswith('.exe')


def _der(name, *arguments):
    done = subprocess.run(['openssl', *arguments, '-in', name, '-outform', 'DER'], cwd=_where,
                          check=True, capture_output=True)
    return done.stdout


def _whole_answer(status, fields, body):
    lines = [f'HTTP/1.1 {status} {http.HTTPStatus(status).phrase}',
             *(f'{name}: {value}' for name, value in fields.items()),
             f'Content-Length: {len(body)}', '', '']
    return '\r\n'.join(lines).encode() + body


def _write_for_windows(sites):
    """The same web as a file, small_web.txt, for a Windows program: it has servers of its own in
    it (../tests/web_client_small_web_windows.cpp, which describes the file), at addresses of
    127.0.0.0/8 that no other run of this script has at the time."""
    net = '127.%d.%d' % (1 + os.getpid() // 250 % 250, 1 + os.getpid() % 250)
    lines = [f'names {net}.1', 'trust ' + _der('authority.pem', 'x509').hex()]
    for at, (site, pages) in enumerate(sites.items(), 2):
        scheme, host = site.split('://')
        own = '- -'
        if scheme == 'https':
            _certificate(host)
            key = _der(f'{host}.key', 'ec')  # RFC 5915: a version, then the 32 bytes
            own = _der(f'{host}.pem', 'x509').hex() + ' ' + key.partition(b'\x04\x20')[2][:32].hex()
        lines.append(f'site {scheme} {host} {net}.{at} {own}')
        lines += [f'page {path} {_whole_answer(*page).hex()}'
                  for path, page in {**pages, '*': NO_PAGE}.items()]
    (_where / 'small_web.txt').write_text('\n'.join(lines) + '\n')


def enter(sites, tickets=2, at=None):
    """Starts this script again in the network, and there a server for each of `sites`: an origin
    as 'https://name' with its pages, each a path with (status, fields, body), or as
    'imaps://name' or 'domain-s://name' (DNS over TLS) with a function that talks to a client over
    two files. A name that begins with 'false.' or 'our.' has a certificate of an authority that
    the system does not trust. The examples find that authority as `ours.pem`. An https server
    sends as many `tickets` as OpenSSL does unless told, by themselves after the handshake: they
    may come with the answer or before it, so a program that counts its reads wants none. `at` has
    the address of a name that is to have a certain one, on Linux."""
    global _where
    if _for_windows():
        _where = pathlib.Path(run_dir.make('small_web'))
        for name in ('authority', 'ours'):
            _authority(name)
        _write_for_windows(sites)
        return
    hosts = {site.split('://')[1]: f'127.0.0.{at}' for at, site in enumerate(sites, 2)}
    hosts.update(at or {})
    small_network.enter({host: [(small_network.A, address)] for host, address in hosts.items()})
    for address in (at or {}).values():
        netns.sh('ip', 'addr', 'add', f'{address}/32', 'dev', 'lo')
    _where = pathlib.Path(run_dir.make('small_web'))
    for name in ('authority', 'ours'):
        _authority(name)
    small_network.put_file(AUTHORITIES, (_where / 'authority.pem').read_text())
    for site, what in sites.items():
        scheme, host = site.split('://')
        handler = _line_handler(what) if callable(what) else _web_handler(what)
        server = _Server((hosts[host], PORTS[scheme]), handler)
        if scheme != 'http':
            server.socket = _context(host, tickets).wrap_socket(
                server.socket, server_side=True, do_handshake_on_connect=False)
        threading.Thread(target=server.serve_forever, daemon=True).start()


def has_file(name, content):
    """Puts a file where the examples run."""
    (_where / name).write_bytes(content)


def run(*arguments):
    """Runs the example with the arguments, and shows its command line and all that it says. Where
    there is no io_uring the test is skipped."""
    print('$', pathlib.Path(sys.argv[1]).name.removesuffix('.exe'), *arguments, flush=True)
    # WSL passes a Windows program's errors and its output on separately, in no fixed order, so
    # they are taken apart there, and the errors shown first, as `fetch` writes them.
    apart = _for_windows()
    done = subprocess.run([str(pathlib.Path(sys.argv[1]).resolve()), *sys.argv[2:], *arguments],
                          cwd=_where, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE if apart else subprocess.STDOUT,
                          timeout=30, check=False)
    said = ((done.stderr or b'') + done.stdout).decode('utf-8', 'replace')
    print(said, end='', flush=True)
    if 'no sockets: this system' in said:
        print('SKIP: no io_uring', flush=True)
        sys.exit(77)
    return done.returncode


loses = small_network.loses  # with a full disk: for arguments that `run` was given before
