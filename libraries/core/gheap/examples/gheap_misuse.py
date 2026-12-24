"""Starts gheap_misuse, whose command is this script's arguments, once for each mistake and
heap, and prints what each said before it ended the program, or that it said nothing."""
import re
import subprocess
import sys

MISTAKES = ('freed twice', 'freed in the middle', 'written to after its free',
            'the same, 50 bytes in', 'written past its end')


def answer(heap, mistake):
    ran = subprocess.run(sys.argv[1:] + [heap, mistake], capture_output=True, text=True,
                         timeout=20)
    said = re.sub(r'^vtr panic: gheap: | \(\S+:\d+\)$', '', ran.stderr.strip())
    if bool(said) != (ran.returncode != 0):
        sys.exit('%s, %s: status %d and %r' % (heap, mistake, ran.returncode, said))
    return said or 'nothing noticed'


print('%-27s %-30s %s' % ('', 'this heap', "glibc's malloc"))
for mistake in MISTAKES:
    print('%-27s %-30s %s' % (mistake, answer('this heap', mistake), answer('malloc', mistake)))
