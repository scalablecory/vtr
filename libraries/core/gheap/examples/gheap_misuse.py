"""Starts gheap_misuse, whose command is this script's arguments, once for each mistake and
heap, and prints which mistakes ended the program, and with what complaint.

glibc's column is what GLIBC's version answers, checked where that version runs. Another
version may find more or say it in other words: a difference there is a note on standard
error, and no failure."""
import platform
import re
import subprocess
import sys

GLIBC = '2.39'
NOTHING = 'nothing noticed'
MISTAKES = {  # and glibc's answers
    'freed twice': 'double free',
    'freed in the middle': 'invalid pointer',
    'written to after its free': NOTHING,
    'the same, 50 bytes in': NOTHING,
    'written past its end': NOTHING,
}


def answer(heap, mistake):
    ran = subprocess.run(sys.argv[1:] + [heap, mistake], capture_output=True, text=True,
                         timeout=20)
    # On an emulated machine (qemu-aarch64) the emulator has a last line of its own.
    said = re.sub(r'\nqemu: uncaught target signal [^\n]*\n$', '', ran.stderr)
    said = re.sub(r'^vtr panic: gheap: | \(\S+:\d+\)$', '', said.strip())
    if bool(said) != (ran.returncode != 0):
        sys.exit('%s, %s: status %d and %r' % (heap, mistake, ran.returncode, said))
    return said or NOTHING


print('%-27s %-30s %s' % ('', 'this heap', 'malloc of glibc ' + GLIBC))
for mistake, known in MISTAKES.items():
    here = answer('malloc', mistake)
    if known not in here:
        found = '%s: malloc here answers %r, and glibc %s %r' % (mistake, here, GLIBC, known)
        if platform.libc_ver() == ('glibc', GLIBC):
            sys.exit(found)
        print(found, file=sys.stderr)
    print('%-27s %-30s %s' % (mistake, answer('this heap', mistake), known))
