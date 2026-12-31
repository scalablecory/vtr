#!/usr/bin/env python3
"""The load tool against an https server that is not vtr's: Python's, whose TLS is OpenSSL, with
certificates that openssl makes for this run.

Usage: load_https_test.py LOAD PLAIN_SERVER
"""
import contextlib
import http.server
import json
import pathlib
import socket
import ssl
import subprocess
import sys
import threading
import unittest

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import run_dir  # noqa: E402

from running import found, load, main, number  # noqa: E402

WHERE = pathlib.Path(run_dir.make('load_https'))


def openssl(*words):
    return subprocess.run(['openssl', *map(str, words)], cwd=WHERE, check=True,
                          capture_output=True, text=True).stdout


def self_signed(name, host):
    """NAME.pem and NAME.key: a certificate that a server made for itself."""
    openssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
            '-keyout', name + '.key', '-out', name + '.pem', '-days', '2', '-subj', '/CN=' + name,
            '-addext', 'subjectAltName=' + host)


class Page(http.server.BaseHTTPRequestHandler):
    """A short page on a connection that stays."""
    protocol_version = 'HTTP/1.1'
    disable_nagle_algorithm = True
    wbufsize = -1
    each = 0  # answers on a connection; 0: all

    def do_GET(self):  # noqa: N802
        self.answers = getattr(self, 'answers', 0) + 1
        self.send_response(200)
        self.send_header('Content-Length', '5')
        if self.answers == self.each:
            self.send_header('Connection', 'close')
        self.end_headers()
        self.wfile.write(b'hello')

    def log_message(self, *_):
        pass


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, *_):  # the tool hangs up at its end
        pass


@contextlib.contextmanager
def https(name, each=0, newest=ssl.TLSVersion.TLSv1_3, curve=None):
    """The port of a server with this certificate."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    if curve:  # the only one for the key exchange
        context.set_ecdh_curve(curve)
    context.maximum_version = newest
    context.load_cert_chain(WHERE / (name + '.pem'), WHERE / (name + '.key'))
    context.set_alpn_protocols(['h2', 'http/1.1'])
    server = Server(('127.0.0.1', 0), type('Handler', (Page,), {'each': each}))
    server.socket = context.wrap_socket(server.socket, server_side=True,
                                        do_handshake_on_connect=False)
    thread = threading.Thread(target=server.serve_forever, args=(0.05,), daemon=True)
    thread.start()
    try:
        yield server.server_port
    finally:
        server.shutdown()
        server.server_close()


class Https(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        self_signed('own', 'IP:127.0.0.1')

    def test_a_server_that_openssl_speaks_for(self):
        kept = WHERE / 'kept.json'
        with https('own') as port:
            done = load(port, '--connections=4', '--trust=%s' % (WHERE / 'own.pem'),
                        '--result=%s' % kept, scheme='https')
        self.assertEqual(done.returncode, 0, done.stderr)
        run, = json.loads(kept.read_text())['loads'][0]['runs']
        self.assertGreaterEqual(run['last_port'] - run['first_port'], 3)
        self.assertGreater(run['first_port'], 1023)
        self.assertNotIn('server_did', run)
        self.assertIn('https://127.0.0.1:%d/\nHTTP/1.1 by TLS 1.3 with TLS_AES_128_GCM_SHA256 and '
                      'X25519, 4 connections' % port, done.stdout)
        self.assertGreater(number(done.stdout, 'requests a second'), 100)
        self.assertNotIn('request (', done.stdout)
        self.assertNotIn('requests (', done.stdout)
        self.assertNotIn('new connection', done.stdout)

    def test_one_cipher_and_one_key_exchange_are_offered(self):
        heard = []

        def hear(door):
            with door.accept()[0] as way:
                heard.append(way.recv(4096))
        with socket.create_server(('127.0.0.1', 0)) as door:
            listens = threading.Thread(target=hear, args=(door,), daemon=True)
            listens.start()
            load(door.getsockname()[1], scheme='https')
            listens.join(5)
        hello = heard[0][9:]  # behind the headers of a record and of a message
        suites = hello[35 + hello[34]:]  # behind a version, a random number and a session's name
        self.assertEqual(suites[:4].hex(), '0002' '1301')
        self.assertIn(bytes.fromhex('000a' '0004' '0002' '001d'), suites)  # supported_groups
        with https('own', curve='prime256v1') as port:
            done = load(port, '--trust=%s' % (WHERE / 'own.pem'), scheme='https')
        self.assertEqual((done.returncode, done.stdout), (1, ''))
        self.assertIn('. This program offers TLS_AES_128_GCM_SHA256 and X25519 alone', done.stderr)

    def test_the_fingerprint_that_openssl_prints(self):
        said = openssl('x509', '-in', 'own.pem', '-noout', '-fingerprint', '-sha256')
        with https('own', each=5) as port:
            done = load(port, '--connections=2', '--trust', said.strip().split('=')[1],
                        scheme='https')
        self.assertEqual(done.returncode, 0, done.stderr)
        made, asked = found(r'^([0-9,]+) new connections were made in the measured time, each with '
                            r'a TLS handshake, for ([0-9,]+) requests', done.stdout).groups()
        made, asked = (int(each.replace(',', '')) for each in (made, asked))
        self.assertTrue(abs(asked - 5 * made) <= 20, done.stdout)

    def test_what_is_refused(self):
        with https('own') as port:
            done = load(port, scheme='https')
        self.assertEqual((done.returncode, done.stdout), (1, ''))
        self.assertIn('nobody that is trusted here', done.stderr)
        self.assertIn('load https://127.0.0.1:%d/ --trust FILE.pem' % port, done.stderr)
        with https('own', newest=ssl.TLSVersion.TLSv1_2) as port:
            done = load(port, '--trust=%s' % (WHERE / 'own.pem'), scheme='https')
        self.assertEqual((done.returncode, done.stdout), (1, ''))
        self.assertIn('it does not speak TLS 1.3', done.stderr)
        done = load(1, '--trust=%s' % (WHERE / 'own.key'), scheme='https')
        self.assertEqual(done.returncode, 2)
        self.assertIn('this is a private key', done.stderr)


if __name__ == '__main__':
    main()
