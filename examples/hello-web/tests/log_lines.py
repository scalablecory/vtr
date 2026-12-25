"""The event log's operation lines as the hello-web tests read them (decision 0244).

log::console_sink writes an operation's record with a mark and its number after the
category, an end's time since the start in brackets, and a start's parent at the end:

    +0.031 I http > #2 GET upstream.test/ (in #1)
    +0.331 W http x #2 (300 ms) resolver timed out

`undecorated` gives each such line much as the twins' view does (examples/hello-web/sim/
logged.hpp's logged_line_of, which also marks a cancelled end `<`): a start or a progress
keeps its mark without the number or the parent, an end loses its mark and number and has
its time after it, so a request's end reads as the one line it was before operations:

    +0.031 I http > GET upstream.test/
    +0.331 W http resolver timed out 300 ms

Lines that are not an operation's are left as they are. The text has no colours (SGR).
"""

import re

# An end's time as log::write_elapsed writes it: microseconds below a millisecond,
# milliseconds with a tenth below ten, whole ones below a second, then seconds with a tenth.
ELAPSED = r'(?:\d+ us|\d\.\d ms|\d+ ms|\d+\.\d s)'

# The time, the level letter and the padded category; the mark and the number; an end's
# time; the message; a start's parent.
OPERATION = re.compile(
    r'^(\S+ [A-Z] \S+ +)([>~<x]) #\d+ (?:\(([^)\n]*)\) )?(.*?)(?: \(in #\d+\))?$', re.M)


def undecorated_line(found):
    """One operation line, undecorated (the module's docstring)."""
    head, mark, took, rest = found.groups()
    if took is None:  # a start or a progress
        return head + mark + ' ' + rest
    return head + rest + ' ' + took


def undecorated(text):
    """TEXT with each operation line undecorated (the module's docstring)."""
    return OPERATION.sub(undecorated_line, text)
