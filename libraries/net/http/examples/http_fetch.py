"""Runs http_fetch (the command given) against four weather stations made here: one that
answers (its log chunked, 200 KB in pieces), a port where nobody listens, one that takes
the connection and never answers, and one that hangs up in the middle of its log."""
import http.server
import socket
import subprocess
import sys
import threading


class Station(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'  # keeps the connection for the second request

    def do_GET(self):
        if self.path == '/reading':
            body = b'21.4 C, 48 %, 1013 hPa\n'
            self.send_response(200)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self.send_response(200)
        self.send_header('Transfer-Encoding', 'chunked')
        self.end_headers()
        line = b'2026-12-25T10:00:00Z 21.4 C\n'
        for n in range(100):  # 100 chunks of 72 lines: 201600 bytes
            if self.server.cut and n == 50:
                self.connection.shutdown(socket.SHUT_RDWR)  # power lost mid-log
                return
            piece = line * 72
            self.wfile.write(b'%x\r\n%s\r\n' % (len(piece), piece))
        self.wfile.write(b'0\r\n\r\n')

    def log_message(self, *args):
        pass


def station(cut):
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Station)
    server.cut = cut
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_address[1]


good = station(cut=False)
with socket.socket() as probe:  # a port that was free a moment ago: nobody listens there
    probe.bind(('127.0.0.1', 0))
    nobody = probe.getsockname()[1]
silent = socket.socket()
silent.bind(('127.0.0.1', 0))
silent.listen()  # the kernel takes the connection; nobody reads the request
cut = station(cut=True)

ports = [good, nobody, silent.getsockname()[1], cut]
result = subprocess.run(sys.argv[1:] + [str(p) for p in ports], capture_output=True, text=True,
                        timeout=60)
out = result.stdout
for port, name in zip(ports, ['good', 'nobody', 'silent', 'cut']):
    out = out.replace(f'port {port}:', f'port <{name}>:')
print(out, end='')
sys.exit(result.returncode)
