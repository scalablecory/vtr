"""Starts throw_trace_uncaught, whose command is this script's arguments, and prints what it
writes to standard error. It must end as without its handler: by SIGABRT, so that a core
dump is still written where the system keeps them."""
import signal
import subprocess
import sys

ran = subprocess.run(sys.argv[1:], capture_output=True, text=True, timeout=20)
if ran.returncode != -signal.SIGABRT or ran.stdout:
    sys.exit('it ended with %d and printed %r' % (ran.returncode, ran.stdout))
print(ran.stderr, end='')
