"""Runs the program that this script's arguments name as on a terminal, and prints all that it
writes there: its output and its standard error, in their order. For a program that ends by
abort() it adds the word that a shell adds. A Windows program gets a pipe in place of the
terminal, so its output comes when it ends."""
import os
import pty
import signal
import subprocess
import sys


def on_terminal(command):
    """What `command` writes to a terminal, and its exit status."""
    ours, terminal = pty.openpty()
    program = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=terminal,
                               stderr=terminal)
    os.close(terminal)
    text = b''
    while True:
        try:
            part = os.read(ours, 65536)
        except OSError:  # Linux's word for the end, once no program has the terminal open
            break
        if not part:
            break
        text += part
    return text, program.wait(timeout=20)


def on_pipe(command):
    """The same for a program that writes to a pipe."""
    done = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=50, check=False)
    return done.stdout, done.returncode


run = on_pipe if sys.argv[1].endswith('.exe') else on_terminal
written, status = run(sys.argv[1:])
print(written.decode().replace('\r\n', '\n'), end='')
if status == -signal.SIGABRT:
    print('Aborted')
elif status != 0:
    sys.exit('it ended with %d' % status)
