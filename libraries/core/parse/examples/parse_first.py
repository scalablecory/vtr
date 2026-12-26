#!/usr/bin/env python3
"""Runs parse_first (the command given) on a mail that arrives in three pieces, with a cut
between CR and LF and one inside the five bytes that end it; then on two that are not right."""
import pathlib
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
