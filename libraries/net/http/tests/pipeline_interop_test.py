#!/usr/bin/env python3
"""Interoperability of the pipelined HTTP/1.1 client (on io_uring sockets) with independent
servers: Python's http.server (HTTP/1.1, keep-alive, files) and the vtr server, nginx too
when it is installed. Each server answers COUNT requests made by WORKERS coroutines on one
connection; every response must belong to its own request (the path is in the body).

Usage: pipeline_interop_test.py CLIENT HELLO_SERVER. Exits 77 (skipped) when no server
other than vtr's own can run here."""
import functools
import contextlib
import http.server
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

COUNT, WORKERS = 60, 8


def run_client(client, port, expect):
    p = subprocess.run([client, str(port), str(COUNT), str(WORKERS)], capture_output=True,
                       text=True, timeout=30)
    assert p.returncode == 0, (p.returncode, p.stdout, p.stderr)
    seen = {}
    for line in p.stdout.splitlines():
        i, method, status, *body = line.split(' ', 3)
        seen[int(i)] = (method, int(status), body[0] if body else '')
    assert sorted(seen) == list(range(COUNT)), sorted(seen)
    for i, (method, status, body) in seen.items():
        assert status == 200, (i, status)
        want = '' if method == 'HEAD' else expect(i)
        assert body == want, (i, method, body, want)
    return p.stderr.strip()


class Quiet(http.server.SimpleHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'  # keep-alive, so the requests share one connection

    def log_message(self, *args):
        pass


@contextlib.contextmanager
def nginx_peer(command, root, timeout=3):
    """Own the listening port through exec; readiness requires an HTTP response.

    NGINX is nginx's inherited-listener interface. The observer closes its separate
    connection; nginx keeps accepting, unlike the single-connection vtr example.
    """
    with socket.socket() as listener, tempfile.TemporaryFile(mode='w+') as log:
        listener.bind(('127.0.0.1', 0))
        listener.listen()
        port = listener.getsockname()[1]
        conf = os.path.join(root, 'nginx.conf')
        with open(conf, 'w') as f:
            f.write('daemon off; master_process off; pid %s/nginx.pid; error_log stderr;\n'
                    'events {}\nhttp { access_log off;\n' % root)
            for name in ('client_body', 'proxy', 'fastcgi', 'uwsgi', 'scgi'):
                f.write(' %s_temp_path %s/%s;\n' % (name, root, name))
            f.write('server { listen 127.0.0.1:%d; root %s; } }\n' % (port, root))
        process = subprocess.Popen(
            [*command, '-p', root, '-c', conf], stdout=log, stderr=log,
            env=dict(os.environ, NGINX='%d;' % listener.fileno()),
            pass_fds=(listener.fileno(),))
        listener.close()  # only nginx owns the bound port from this point
        try:
            deadline = time.monotonic() + timeout
            while True:
                if process.poll() is not None:
                    raise RuntimeError('nginx exited %d during startup' % process.returncode)
                if time.monotonic() >= deadline:
                    raise RuntimeError('nginx HTTP readiness deadline expired')
                try:
                    with socket.create_connection(('127.0.0.1', port), timeout=0.1) as probe:
                        probe.sendall(b'GET /0 HTTP/1.0\r\nHost: localhost\r\n\r\n')
                        response = b''
                        while True:
                            remaining = deadline - time.monotonic()
                            if remaining <= 0:
                                raise RuntimeError('nginx HTTP readiness deadline expired')
                            probe.settimeout(min(0.1, remaining))
                            chunk = probe.recv(4096)
                            if not chunk:
                                break
                            response += chunk
                            if len(response) > 8192:
                                raise RuntimeError('nginx readiness response exceeds bound')
                        if (response.startswith(b'HTTP/1.1 200 ')
                                and response.endswith(b'\r\n\r\nfile 0\n')):
                            break
                except OSError:
                    pass
                time.sleep(0.01)
            yield port
        except BaseException as error:
            if process.poll() is None:
                process.terminate()
            try:
                process.wait(timeout=1)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=1)
            log.seek(0)
            raise RuntimeError('%s\nnginx diagnostics:\n%s' % (error, log.read())) from error
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=1)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=1)


def main(client, hello):
    ran = []
    with tempfile.TemporaryDirectory() as root:
        run_peers(client, hello, root, ran)
    print('pipeline interop ok:', '; '.join(ran))
    return 0 if any(r.startswith(('python', 'nginx')) for r in ran) else 77


def run_peers(client, hello, root, ran):
    for i in range(COUNT):
        with open(os.path.join(root, str(i)), 'w') as f:
            f.write('file %d\n' % i)

    # Python's http.server: one thread per connection, requests read from a buffered file,
    # so pipelined requests are answered in order.
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0),
                                          functools.partial(Quiet, directory=root))
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    try:
        stats = run_client(client, srv.server_address[1], lambda i: 'file %d|' % i)
        ran.append('python http.server (%s)' % stats)
    finally:
        srv.shutdown()
        srv.server_close()

    # nginx uses only owned temporary paths, including distro-default HTTP buffers.
    nginx = shutil.which('nginx')
    if nginx:
        with nginx_peer([nginx], root) as port:
            stats = run_client(client, port, lambda i: 'file %d|' % i)
            ran.append('nginx (%s)' % stats)

    # The vtr server over io_uring (it batches pipelined responses).
    vs = subprocess.Popen([hello], stdout=subprocess.PIPE, text=True)
    try:
        port = int(vs.stdout.readline())
        stats = run_client(client, port, lambda i: 'hello from vtr: GET /%d body 0|' % i)
        ran.append('vtr http_hello (%s)' % stats)
    finally:
        vs.terminate()
        vs.wait()


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:]))
