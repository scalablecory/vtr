"""The VM of a Hyper-V run, at its own address in a network namespace of WSL.

WSL has no route to the Default Switch. Windows has, and relay.cpp is a Windows program that
carries one TCP connection or one client's datagrams over its standard input and output. In a
namespace of its own (tools/netns/netns.py), Front takes the VM's address and starts one relay
for each connection and each UDP client, so that Linux clients work against the VM as they are.
"""
import glob
import os
import pathlib
import re
import socket
import struct
import subprocess
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
WINDOWS = '/mnt/c/Windows'  # a Windows program needs a folder that Windows has
DATAGRAM_MAX = 65535


def newest(pattern):
    """The last of the folders `pattern` names, in the order of their version numbers."""
    found = sorted(glob.glob(pattern), key=lambda p: [int(n) for n in re.findall(r'\d+', p)])
    if not found:
        raise FileNotFoundError(pattern)
    return found[-1]


def build(folder):
    """relay.cpp's program in `folder`: Clang 20 with Microsoft's headers and libraries, which
    Visual Studio's Build Tools installed."""
    tools = newest('/mnt/c/Program Files*/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*')
    kit = newest('/mnt/c/Program Files*/Windows Kits/10')
    version = os.path.basename(newest(kit + '/Lib/10.*'))
    folder.mkdir(parents=True, exist_ok=True)
    program = folder / 'relay.exe'
    subprocess.run(
        ['clang++-20', '--target=x86_64-pc-windows-msvc', '-Xmicrosoft-visualc-tools-root', tools,
         '-Xmicrosoft-windows-sdk-root', kit, '-Xmicrosoft-windows-sdk-version', version,
         '-fms-compatibility-version=19.' + os.path.basename(tools).split('.')[1],
         '-std=c++23', '-O2', '-Wall', '-Wextra', '-Werror', '-fms-runtime-lib=static',
         '-fuse-ld=lld', str(HERE / 'relay.cpp'), '-o', str(program), '-lws2_32', '-liphlpapi'],
        check=True)
    return program


def framed(data):
    """A datagram as the relay takes it and gives it."""
    return struct.pack('<H', len(data)) + data


def unframed(stream):
    """The next datagram of the relay's output, or None at its end."""
    head = stream.read(2)
    if len(head) < 2:
        return None
    size, = struct.unpack('<H', head)
    data = stream.read(size)
    return data if len(data) == size else None


class Front:
    """`address` on the namespace's own interface, each of its ports led to the same port of
    `to` (the address as Windows reaches it) by `command`, a relay's program and its words up
    to the protocol. Each relay ends after `seconds`; `alive()` says if the run still goes on:
    without it nothing new is started."""

    def __init__(self, command, seconds, address, alive, to=None):
        self.command, self.seconds, self.alive = command, seconds, alive
        self.address, self.to = address, to or address
        self.started, self.sockets, self.threads = [], [], []
        self.closing = False
        self.lock = threading.Lock()

    def thread(self, what, *args):
        made = threading.Thread(target=what, args=args, daemon=True)
        self.threads.append(made)
        made.start()

    def relay(self, protocol, port, **streams):
        with self.lock:
            if self.closing or not self.alive():
                raise ConnectionError('the run is over')
            made = subprocess.Popen(
                [*self.command, str(self.seconds), protocol, self.to, str(port)], cwd=WINDOWS,
                **streams)
            self.started.append(made)
        return made

    def socket(self, kind, port):
        found = socket.getaddrinfo(self.address, port, type=kind)[0]
        made = socket.socket(found[0], kind)
        made.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sockets.append(made)
        made.bind(found[4])
        return made

    def tcp(self, port):
        listener = self.socket(socket.SOCK_STREAM, port)
        listener.listen(64)

        def serve():
            while not self.closing:
                try:
                    client, _ = listener.accept()
                except OSError:  # close() ended the wait, or there is no descriptor left
                    time.sleep(0.05)
                    continue
                with client:
                    try:
                        self.relay('tcp', port, stdin=client, stdout=client)
                    except OSError:
                        pass  # the client sees its connection close
        self.thread(serve)

    def udp(self, port):
        server = self.socket(socket.SOCK_DGRAM, port)
        relays = {}

        def back(client, made):
            with made.stdout:
                while (data := unframed(made.stdout)) is not None:
                    if not self.closing:
                        server.sendto(data, client)

        def serve():
            while True:
                data, client = server.recvfrom(DATAGRAM_MAX)
                if self.closing:
                    break
                try:
                    if client not in relays or relays[client].poll() is not None:
                        relays[client] = self.relay('udp', port, stdin=subprocess.PIPE,
                                                    stdout=subprocess.PIPE)
                        self.thread(back, client, relays[client])
                    relays[client].stdin.write(framed(data))
                    relays[client].stdin.flush()
                except OSError:
                    pass  # a datagram lost
        self.thread(serve)

    def close(self):
        """Ends every relay that this started, and stops serving."""
        with self.lock:
            self.closing = True
        for made in self.sockets:
            try:
                made.shutdown(socket.SHUT_RDWR)  # ends its thread's wait
            except OSError:
                pass  # said of one that is not connected, and done all the same
        for made in self.started:
            if made.poll() is None:
                made.kill()
            made.wait()
        for made in self.threads:
            made.join()
        for made in self.sockets:
            made.close()
        for made in self.started:
            if made.stdin:
                try:
                    made.stdin.close()
                except OSError:
                    pass  # it had something left for a relay that is gone
