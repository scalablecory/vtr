#!/usr/bin/env python3
"""Runs parse_first (the command given) on a mail that arrives in three pieces, with a cut
between CR and LF and one inside the five bytes that end it; then on two that are not right."""
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import show  # noqa: E402

if show(r"""(printf 'Hello,\r'; sleep 1; printf '\n..bashrc is back.\r\n.'; sleep 1; """
        r"""printf '\r\n') | ./parse_first""") != 0:
    sys.exit(1)
for wrong in (r"""printf 'Hello,\r\nthe key is' | ./parse_first""",
              r"""printf 'Hello,\n.\r\n' | ./parse_first"""):
    if show(wrong) == 0:
        sys.exit('it took a wrong mail for a good one')

# Without a word unless it goes wrong: a dot and an LF are wrong at once, not when more comes,
# and a mail that cannot be written, or read, is not taken for one that was.
with subprocess.Popen(sys.argv[1:], stdin=subprocess.PIPE, stderr=subprocess.DEVNULL) as waits:
    waits.stdin.write(b'.\n')
    waits.stdin.flush()
    if waits.wait(timeout=20) != 1:
        sys.exit('it did not refuse a dot with an LF')
with open('/dev/full', 'wb') as full, subprocess.Popen(
        sys.argv[1:], stdin=subprocess.PIPE, stdout=full, stderr=subprocess.PIPE) as stuck:
    if b'written' not in stuck.communicate(b'Hello,\r\n.\r\n')[1] or stuck.returncode != 1:
        sys.exit('it lost a mail and did not say so')
with subprocess.Popen(['sh', '-c', '"$0" < /', sys.argv[1]], stderr=subprocess.PIPE) as root:
    if b'cannot be read' not in root.communicate()[1] or root.returncode != 1:
        sys.exit('it took a directory for a mail that ends early')
