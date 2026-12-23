#!/usr/bin/env python3
"""hello-web's UEFI image with a serial reader that stops (ctest hello_web_serial_stall_qemu):
the event log's console must not hold the only core while the UART cannot send.

QEMU's serial port (COM1's 16550) goes to a FIFO pair (`-chardev pipe`) whose output pipe
this test shrinks to one page and reads on a thread. QEMU's 16550 sends at its baud rate
(115,200: about 11 KB/s) while the pipe takes its bytes; once the thread stops and the
pipe is full, it holds the transmitter busy (LSR.THRE clear), as a line whose reader
holds it off does. x86_64 only: QEMU's PL011 blocks the guest's CPU thread in the write
instead (hw/char/pl011.c's pl011_write_txdata), which no guest code can avoid. In order:

1. boot: the mDNS ready line read through the pipe, the address from resolving vtr.local;
2. baseline: GETs of /items/1 with the reader running, each request a log line;
3. stall: the reader stops; GETs until the pipe is full (FIONREAD), then the same GETs,
   each answered, the slowest within STALL_FACTOR of the baseline's slowest (a console
   that polls the UART per byte stops answering here: no answer within 20 s);
4. resume: the reader drains the pipe and the console goes quiet; then GET / has its log
   line, and a line after the stall says lines were lost (the paced console's notice of
   lines it cut, or the drain's report of records a full ring dropped: LOSS_LINE).

usage: serial_stall_qemu_test.py IMAGE [--cpu MODEL] [--expect TEXT]...
       (both as hello_qemu_test.py's)
"""
import fcntl
import os
import re
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
sys.path.insert(0, HERE)
import hello_qemu_test as hello  # noqa: E402
import netns  # noqa: E402
import qemu_run  # noqa: E402

READY = re.compile(r'ready: vtr\.local serving HTTP')
# The paced console's notice of lines it cut short (libraries/core/log's paced.hpp): change
# both.
CUT_LINE = r'^log: \d+ console lines? cut short$'
# The drain's report of records a full ring dropped (libraries/core/log's logger.hpp):
# change both.
DROPPED_LINE = r' W log  dropped \d+ records on core 0$'
LOSS_LINE = '(%s|%s)' % (CUT_LINE, DROPPED_LINE)
# The first GET of / in the run, after the stall (the others are of /items/1).
REQUEST_LINE = r' I http %s GET / HTTP/1\.1 200 ' % re.escape(hello.HOST_ADDR)
PIPE_BYTES = 4096   # the output pipe's size: one page, the smallest Linux allows
BASELINE = 20       # GETs with the reader running
STALLED = 20        # GETs measured with the pipe full
# Seconds at most to fill the pipe with the GETs' log lines: QEMU sends at the UART's
# 115,200 baud (about 11 KB/s), so a page takes under one.
FILL_S = 10
# The slowest stalled GET may take this many times the slowest baseline one, plus FLOOR_S: a
# generous margin for a loaded machine. The polled console takes seconds per GET.
STALL_FACTOR = 10
FLOOR_S = 0.5


class Reader(threading.Thread):
    """Copies the serial pipe into `sink` while `running` is set."""

    def __init__(self, fd, sink):
        super().__init__(daemon=True)
        self.fd, self.sink = fd, sink
        self.running = threading.Event()
        self.running.set()
        self.lock = threading.Lock()
        self.done = False

    def run(self):
        while not self.done:
            if not self.running.wait(0.05):
                continue
            try:
                data = os.read(self.fd, 65536)
            except BlockingIOError:
                time.sleep(0.01)
                continue
            with self.lock:
                self.sink.extend(data)

    def text(self):
        with self.lock:
            raw = bytes(self.sink)
        text = raw.decode('utf-8', 'replace').replace('\r\n', '\n')
        return qemu_run.screen_text_module().SGR.sub('', text)


def queued(fd):
    """Bytes waiting in the pipe."""
    return struct.unpack('i', fcntl.ioctl(fd, termios.FIONREAD, b'\0\0\0\0'))[0]


def timed_get(addr, path):
    started = time.monotonic()
    got = hello.get(addr, path)
    return got, time.monotonic() - started


def wait_for(reader, guest, pattern, deadline, what):
    while time.monotonic() < deadline and guest.poll() is None:
        found = re.search(pattern, reader.text(), re.MULTILINE)
        if found:
            return found
        time.sleep(0.2)
    raise RuntimeError('no %s on the console' % what)


def wait_quiet(reader, deadline):
    """Until the console has not grown for a second: the drain caught up."""
    size, since = len(reader.text()), time.monotonic()
    while time.monotonic() < deadline:
        time.sleep(0.2)
        now = len(reader.text())
        if now != size:
            size, since = now, time.monotonic()
        elif time.monotonic() - since >= 1:
            return
    raise RuntimeError('the console did not go quiet after the stall')


def serial_to_pipe(cmd, prefix):
    """`cmd` with its serial port on the FIFO pair at `prefix` (.in and .out)."""
    at = cmd.index('-serial')
    return cmd[:at] + ['-chardev', 'pipe,id=ser0,path=' + prefix, '-serial', 'chardev:ser0'] + \
        cmd[at + 2:]


def run(image, tmp, log):
    prefix = os.path.join(tmp, 'serial')
    os.mkfifo(prefix + '.in')
    os.mkfifo(prefix + '.out')
    fd = os.open(prefix + '.out', os.O_RDONLY | os.O_NONBLOCK)
    fcntl.fcntl(fd, fcntl.F_SETPIPE_SZ, PIPE_BYTES)
    reader = Reader(fd, bytearray())
    reader.start()
    guest = subprocess.Popen(serial_to_pipe(hello.boot_command(image, 'x86_64', tmp), prefix),
                             stdout=log, stderr=subprocess.STDOUT)
    try:
        # 1. Boot.
        wait_for(reader, guest, READY.pattern, time.monotonic() + 30, 'ready line')
        absent = hello.missing_texts(reader.text())
        if absent:
            raise RuntimeError('not on the console: %r' % absent)
        addr = netns.resolve('vtr', time.time() + 10)
        if not addr or not addr.startswith('192.168.100.'):
            raise RuntimeError('vtr.local resolved to %r, not the lease' % (addr,))
        # 2. Baseline, the reader running.
        base = []
        for _ in range(BASELINE):
            got, took = timed_get(addr, '/items/1')
            if got[0] != 200:
                raise RuntimeError('baseline GET: %r' % (got,))
            base.append(took)
        # 3. The reader stops; the pipe fills from the requests' log lines.
        reader.running.clear()
        time.sleep(0.2)
        stopped_at = len(reader.text())
        sent = 0
        deadline = time.monotonic() + FILL_S
        while queued(fd) < PIPE_BYTES:
            if time.monotonic() > deadline:
                raise RuntimeError('the pipe holds %d bytes after %d GETs' % (queued(fd), sent))
            got, _ = timed_get(addr, '/items/1')
            if got[0] != 200:
                raise RuntimeError('GET %d while the pipe filled: %r' % (sent, got))
            sent += 1
        stalled = []
        for _ in range(STALLED):
            got, took = timed_get(addr, '/items/1')
            if got[0] != 200:
                raise RuntimeError('GET with the serial port stalled: %r' % (got,))
            stalled.append(took)
        bound = STALL_FACTOR * max(base) + FLOOR_S
        print('serial_stall_qemu: %d GETs filled the pipe; baseline slowest %.1f ms, stalled '
              'slowest %.1f ms (bound %.1f ms)' % (sent, max(base) * 1000, max(stalled) * 1000,
                                                    bound * 1000))
        if max(stalled) > bound:
            raise RuntimeError('a GET took %.1f ms with the serial port stalled, over %.1f ms'
                               % (max(stalled) * 1000, bound * 1000))
        # 4. The reader resumes: the lines lost are reported, and new lines go out.
        reader.running.set()
        wait_quiet(reader, time.monotonic() + 20)
        got, _ = timed_get(addr, '/')
        if got[0] != 200:
            raise RuntimeError('GET after the stall: %r' % (got,))
        wait_for(reader, guest, REQUEST_LINE, time.monotonic() + 10,
                 'log line of the GET after the stall')
        after = reader.text()[stopped_at:]
        losses = re.findall(LOSS_LINE, after, re.MULTILINE)
        if not losses:
            raise RuntimeError('no line after the stall says lines were lost')
        print('serial_stall_qemu: after the stall: %d loss reports, the first "%s"'
              % (len(losses), losses[0]))
        return None, reader
    except RuntimeError as e:
        return str(e), reader
    finally:
        guest.kill()
        guest.wait()
        reader.done = True
        reader.running.set()


def main():
    image = sys.argv[1]
    netns.reexec_in_netns()
    netns.setup_tap('tap0', hello.HOST_ADDR + '/24')
    dns = netns.Dnsmasq('tap0')
    tmp = tempfile.mkdtemp(prefix='vtr-serial-stall-')
    log = qemu_run.output_file()
    started = time.monotonic()
    try:
        problem, reader = run(image, tmp, log)
    finally:
        dns.stop()
    if problem:
        whole = os.path.join(tmp, 'console.txt')
        with open(whole, 'w') as f:
            f.write(reader.text())
        print('serial_stall_qemu: the whole console is in %s' % whole)
        sys.stdout.write(reader.text()[-4000:])
        sys.stdout.write(hello.output(log)[-2000:])
        sys.exit('serial_stall_qemu FAILED: ' + problem)
    print('serial_stall_qemu ok: %.1f s' % (time.monotonic() - started))


if __name__ == '__main__':
    main()
