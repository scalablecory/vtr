"""Exercise the image error oracle over owned loopback TCP, without a VM."""
from contextlib import contextmanager, redirect_stdout
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import importlib.util
import io
from pathlib import Path
import threading
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    'hello_keepalive_fixture', ROOT / 'examples/hello-web/tests/hello_qemu_test.py')
hello = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(hello)
CONNECTION = hello.http.client.HTTPConnection
IMAGE = 'image: build ' + 'a' * 40 + ' at 0x' + '0' * 16 + '\n'
PAGES = {
    '/fail': ('<title>500 Internal Server Error</title><style>\n' + IMAGE +
              'exception: order_failed\nwhat: the order could not ship\n'
              'trace (the throw first):\n<span class="platform">'
              '  #0 0x1 vtr::raise&lt;...&gt;(...)+0x1\n'
              '<span class="app">  #1 * 0x2 take(...)+0x1</span>\n'
              '<span class="app">  #2 * 0x3 ship(...)+0x1</span>\n'
              '<span class="app">  #3 * 0x4 fail(...) (awaited)</span>\n'
              '  #4 0x5 vtr::web::router&lt;...&gt;::pull_body(...) (awaited)\n'
              '  #5 0x6 vtr::detail::run_detached(...) (awaited)\n'
              '</span>caused by: vtr::state_conflict\ncode: out of range\n'
              'what: out of range\ntrace (the throw first):\n<span class="platform">\n'
              '<span class="app">  #3 * 0x4 ship(...) (awaited)</span>\n'
              '  (3 awaited frames as above)\n'
              "</span>  (* the application's frames; the others are the platform's)\n"),
    '/fail/plain': ('<title>500 Internal Server Error</title><style>\n' + IMAGE +
                    'exception: oops\nwhat: &lt;oops&gt; &amp; &quot;why&quot;\n'
                    'trace (the throw first):\n<span class="platform">'
                    '<span class="app">  #0 * 0x1 fail_plain()+0x1</span>\n'
                    "</span>  (* the application's frames; the others are the platform's)\n"),
}


@contextmanager
def peer(close_path=None, body=b'', item=b'{"id":0,"name":"boot"}', home_status=200):
    requests = []

    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def setup(self):
            super().setup()
            self.connection.settimeout(2)

        def log_message(self, *args):
            pass

        def do_GET(self):
            requests.append((self.path, self.connection))
            page = body[self.path].encode() if isinstance(body, dict) and \
                self.path in body else body
            status, data = (500, page) if self.path.startswith('/fail') else (
                (200, item) if self.path == '/items/0' else (home_status, b'hello'))
            self.send_response(status)
            self.send_header('Content-Length', str(len(data)))
            if self.path == close_path:
                self.send_header('Connection', 'close')
                self.close_connection = True
            self.end_headers()
            self.wfile.write(data)

    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    server.block_on_close = True
    worker = threading.Thread(target=server.serve_forever, kwargs={'poll_interval': 0.01})
    worker.start()

    def connect(addr, port=80, **kwargs):
        kwargs['timeout'] = 2
        return CONNECTION('127.0.0.1', server.server_port, **kwargs)

    try:
        with patch.object(hello.http.client, 'HTTPConnection', side_effect=connect), \
                redirect_stdout(io.StringIO()):
            yield requests
    finally:
        server.shutdown()
        server.server_close()
        worker.join(timeout=3)
        if worker.is_alive():
            raise RuntimeError('loopback server did not stop')


class HelloKeepalive(unittest.TestCase):
    def test_kept_transport_and_separate_liveness(self):
        with peer() as requests:
            self.assertIsNone(hello.check_fail('fixture', False))
        self.assertEqual([p for p, _ in requests],
                         ['/fail', '/items/0', '/', '/fail/plain', '/items/0', '/'])
        for start in (0, 3):
            self.assertIs(requests[start][1], requests[start + 1][1])
            self.assertIsNot(requests[start][1], requests[start + 2][1])

    def test_close_after_either_response_is_rejected(self):
        for path in ('/fail', '/fail/plain', '/items/0'):
            with self.subTest(path=path), peer(close_path=path):
                self.assertIsNotNone(hello.check_fail('fixture', False))

    def test_body_and_new_connection_checks_remain(self):
        for options in ({'body': b'unexpected'}, {'item': b'wrong'}, {'home_status': 503}):
            with self.subTest(options=options), peer(**options):
                self.assertIsNotNone(hello.check_fail('fixture', False))
        with peer():
            self.assertIn('page lacks', hello.check_fail('fixture', True))

    def test_pages_and_each_required_fragment_and_frame(self):
        with peer(body=PAGES):
            self.assertIsNone(hello.check_fail('fixture', True))
        for path in PAGES:
            fragments = list(hello.PAGE_PARTS[path])
            for expression in (hello.PAGE_IMAGE, *hello.PAGE_NAMED[path]):
                fragments.append(expression.search(PAGES[path]).group())
            for fragment in fragments:
                pages = dict(PAGES)
                pages[path] = pages[path].replace(fragment, '')
                with self.subTest(path=path, fragment=fragment), peer(body=pages):
                    self.assertIsNotNone(hello.check_fail('fixture', True))
