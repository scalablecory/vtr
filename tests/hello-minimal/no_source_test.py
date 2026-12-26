#!/usr/bin/env python3
"""no_source_test.py PROGRAM: PROGRAM, linked from sourceless.cpp, has the error page's line
table (libraries/core/throw-trace/src/lines.cpp's format) and none of that file's text in it:
an application that names web::error_page_without_source ships no source line. That the same
statement is in a program with web::error_page is hello_web_linux's and hello_web_qemu's
check, which read it off the page."""
import sys

STATEMENT = b'vtr::raise<vtr::state_conflict>(vtr::errc::out_of_range)'
LINE_TABLE = b'VTL3'


def main(path):
    with open(path, 'rb') as f:
        program = f.read()
    if LINE_TABLE not in program:
        sys.exit('no_source FAILED: %s has no line table, so it proves nothing' % path)
    if STATEMENT in program:
        sys.exit('no_source FAILED: %s holds the source line %r' % (path, STATEMENT.decode()))
    print('no_source ok: a line table, and no source line')


if __name__ == '__main__':
    main(sys.argv[1])
