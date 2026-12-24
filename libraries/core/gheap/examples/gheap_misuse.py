"""Starts gheap_misuse, whose command is this script's arguments, once for each mistake, and
prints what it said: the panic's message, or its own line when it lived."""
import re
import subprocess
import sys

MISTAKES = ('freed twice', 'freed in the middle', 'freed with a wrong size',
            "malloc's block freed here", 'written to after its free', 'written past its end')

for mistake in MISTAKES:
    ran = subprocess.run(sys.argv[1:] + [mistake], capture_output=True, text=True, timeout=20)
    panic = re.search(r'vtr panic: (.*) \(', ran.stderr)
    if panic and ran.returncode == 0:
        sys.exit('%s: it panicked and yet ended well' % mistake)
    print('%-26s %s' % (mistake + ':', panic.group(1) if panic else ran.stdout.strip()))
