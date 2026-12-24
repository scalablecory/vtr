"""The options of the sockets another process listens on, which its accepted connections
inherit. For a Linux host started by the test: the descriptors are copied with
pidfd_getfd(2), so the process must be one the caller may trace (its child)."""
import ctypes
import os
import socket

SYS_PIDFD_GETFD = 438  # the same number on every architecture


def nodelay(pid):
    """{port: whether TCP_NODELAY is set} over `pid`'s listening TCP sockets; False if any
    of a port's sockets is without it."""
    libc = ctypes.CDLL(None, use_errno=True)
    found = {}
    process = os.pidfd_open(pid)
    try:
        for name in os.listdir('/proc/%d/fd' % pid):
            try:
                if not os.readlink('/proc/%d/fd/%s' % (pid, name)).startswith('socket:'):
                    continue
            except FileNotFoundError:
                continue  # closed since
            copy = libc.syscall(SYS_PIDFD_GETFD, process, int(name), 0)
            if copy < 0:
                raise OSError(ctypes.get_errno(), 'pidfd_getfd of descriptor %s' % name)
            with socket.socket(fileno=copy) as s:
                if (s.family not in (socket.AF_INET, socket.AF_INET6)
                        or s.type != socket.SOCK_STREAM
                        or not s.getsockopt(socket.SOL_SOCKET, socket.SO_ACCEPTCONN)):
                    continue
                port = s.getsockname()[1]
                on = s.getsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY) != 0
                found[port] = found.get(port, True) and on
    finally:
        os.close(process)
    return found
