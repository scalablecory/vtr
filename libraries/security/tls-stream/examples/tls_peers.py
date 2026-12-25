"""Runs tls_first (the command given) against servers on this machine's loopback, in a network of
its own (an unprivileged user and network namespace: no packet leaves, no rights needed).

The servers are Python's ssl module, which is OpenSSL, with an authority and certificates that
openssl makes for this run, valid from an hour ago for a day:

- 127.0.0.1:4433 is `shop.test`: it answers a line with another and ends with close_notify;
- 127.0.0.2:4433 is the same server, asked for under another name;
- 127.0.0.3:4433 has a certificate from an authority the client does not trust;
- 127.0.0.4:4433 speaks plain text, not TLS;
- 127.0.0.5:4433 hangs up after the handshake, without close_notify;
- 127.0.0.6:4433 has no server at all;
- 127.0.0.7:4433 takes the connection and says nothing.
"""
import pathlib
import socket
import ssl
import subprocess
import sys
import threading

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402
import run_dir  # noqa: E402

PORT = 4433


def openssl(*arguments, cwd):
    subprocess.run(['openssl', *arguments], cwd=cwd, check=True, capture_output=True)


def make_credentials(where):
    """An authority, a certificate it signs for shop.test, and a stranger's authority."""
    for name in ('authority', 'stranger'):
        openssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256',
                '-nodes', '-keyout', f'{name}.key', '-out', f'{name}.pem', '-days', '2',
                '-subj', f'/CN=example {name}', '-addext', 'basicConstraints=critical,CA:true',
                '-addext', 'keyUsage=critical,keyCertSign', cwd=where)
    for name, issuer in (('shop', 'authority'), ('other', 'stranger')):
        openssl('req', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
                '-keyout', f'{name}.key', '-out', f'{name}.csr', '-subj', '/CN=shop.test',
                cwd=where)
        (where / f'{name}.ext').write_text('subjectAltName=DNS:shop.test\n')
        openssl('x509', '-req', '-in', f'{name}.csr', '-CA', f'{issuer}.pem', '-CAkey',
                f'{issuer}.key', '-CAcreateserial', '-days', '1', '-extfile', f'{name}.ext',
                '-out', f'{name}.pem', cwd=where)


def _answer(connection, manner):
    with connection:
        try:
            line = connection.recv(1024)
            if manner == 'hang up':
                return  # the socket closes without close_notify
            connection.sendall(b'hello, ' + line.split(b' ')[-1])
            connection.unwrap()  # close_notify, and the client's
        except (OSError, ssl.SSLError):
            pass


def _serve(listener, context, manner):
    held = []
    while True:
        client, _ = listener.accept()
        if manner == 'silent':
            held.append(client)  # open, and never a word
            continue
        if context is None:
            with client:
                client.recv(1024)
                client.sendall(b'HTTP/1.0 400 Bad Request\r\n\r\n')
            continue
        try:
            connection = context.wrap_socket(client, server_side=True)
        except (OSError, ssl.SSLError):
            client.close()
            continue
        threading.Thread(target=_answer, args=(connection, manner), daemon=True).start()


def _context(where, name):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(where / f'{name}.pem', where / f'{name}.key')
    return context


def enter():
    """Starts this script again in a network of its own, makes the credentials and starts the
    servers. Returns the authority's file."""
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    where = pathlib.Path(run_dir.make('tls_peers'))
    make_credentials(where)
    for address, name, manner in (('127.0.0.1', 'shop', 'answer'),
                                  ('127.0.0.2', 'shop', 'answer'),
                                  ('127.0.0.3', 'other', 'answer'),
                                  ('127.0.0.4', None, 'plain'),
                                  ('127.0.0.5', 'shop', 'hang up'),
                                  ('127.0.0.7', None, 'silent')):
        listener = socket.create_server((address, PORT))
        context = _context(where, name) if name else None
        threading.Thread(target=_serve, args=(listener, context, manner), daemon=True).start()
    return where / 'authority.pem'


def run(*arguments, shown=None):
    """Runs the example with the arguments and shows its command line (`shown` in place of
    the arguments, where they hold a temporary path)."""
    print('$', pathlib.Path(sys.argv[1]).name, *(shown or arguments), flush=True)
    subprocess.run(sys.argv[1:] + [str(a) for a in arguments], check=False, timeout=30)


if __name__ == '__main__':
    authority = enter()
    for address, name in (('127.0.0.1', 'shop.test'), ('127.0.0.2', 'www.shop.test'),
                          ('127.0.0.3', 'shop.test'), ('127.0.0.4', 'shop.test'),
                          ('127.0.0.5', 'shop.test'), ('127.0.0.6', 'shop.test'),
                          ('127.0.0.7', 'shop.test')):
        run(address, PORT, name, authority, shown=(address, PORT, name, 'authority.pem'))
    run(shown=())
