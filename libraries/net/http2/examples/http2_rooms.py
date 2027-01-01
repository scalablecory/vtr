"""Starts http2_rooms (the command given) on a file of a million bytes and some and asks it with
curl: the two halves, the lines, the file whole and eight times at once, what is not there, and
two of them over HTTP/1.1."""
import os
import random
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, 'file')
    data = random.Random(7).randbytes(1_000_123)  # its last block is not a whole one
    with open(path, 'wb') as made:
        made.write(data)
    server = subprocess.Popen(sys.argv[1:] + [path, '0', '0'], stdout=subprocess.PIPE, text=True)

    def curl(*args):
        done = subprocess.run(['curl', '-s', '--max-time', '20'] + list(args),
                              capture_output=True, check=False)
        return done.returncode, done.stdout

    try:
        words = server.stdout.readline().split()
        h2 = 'http://127.0.0.1:' + words[0].rsplit(':', 1)[1]
        h1 = 'http://127.0.0.1:' + words[1].rsplit(':', 1)[1]

        print('GET /sketch')
        print('  ' + curl('--http2-prior-knowledge', h2 + '/sketch')[1].decode())

        print('GET /lines')
        got = curl('--http2-prior-knowledge', h2 + '/lines')[1].decode()
        whole = ''.join(f'line {i}\n' for i in range(1, 10_001))
        print(f'  {got.count(chr(10))} lines, in order: {"yes" if got == whole else "no"}')

        print('GET /file')
        code, got = curl('--http2-prior-knowledge', h2 + '/file')
        print(f'  {len(got)} bytes, the file\'s: {"yes" if got == data and code == 0 else "no"}')

        print('GET /file eight times at once, on one connection')
        names = [os.path.join(folder, str(i)) for i in range(8)]
        curl('--http2-prior-knowledge', '--parallel',
             *(word for name in names for word in ('-o', name, h2 + '/file')))
        same = 0
        for name in names:
            with open(name, 'rb') as each:
                same += each.read() == data
        print(f'  the file\'s bytes: {same} of 8')

        print('GET /other')
        print('  ' + curl('--http2-prior-knowledge', h2 + '/other')[1].decode().rstrip())
        print('GET /sketch over HTTP/1.1')
        head, _, text = curl('--http1.1', '-i', h1 + '/sketch')[1].decode().partition('\r\n\r\n')
        size = [line for line in head.split('\r\n') if line.lower().startswith('content-length')]
        print(f'  {size[0] if size else "no length"}: {text}')
        print('GET /file over HTTP/1.1')
        code, got = curl('--http1.1', h1 + '/file')
        print(f'  {len(got)} bytes, the file\'s: {"yes" if got == data and code == 0 else "no"}')
    finally:
        server.kill()
        server.wait()
