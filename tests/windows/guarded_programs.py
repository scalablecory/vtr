"""Checks that each program of a Windows build that links iocp links iocp's guard too.

guarded_programs.py BUILD: reads BUILD/build.ninja, starts nothing. The guard
(hal/windows/iocp/tests/iocp_loopback_only.cpp) ends a program that would let another computer
in; CMake adds it (cmake/vtr.cmake, _vtr_guard_network), and a program that it forgets says
nothing about it.
"""
from pathlib import Path
import sys


def programs(ninja: str) -> dict[str, str]:
    """Each program of a build file, with the statement that links it."""
    found = {}
    # '$' at the end of a line continues it; a statement's own lines are indented.
    for line in ninja.replace('$\n', '').replace('\n ', '\0').split('\n'):
        outputs, colon, _ = line.partition(': ')
        if colon and outputs.startswith('build ') and '.exe' in outputs:
            found[outputs.split()[1]] = line
    return found


def main() -> int:
    ninja = (Path(sys.argv[1]) / 'build.ninja').read_text(encoding='utf-8')
    over = {name: line for name, line in programs(ninja).items() if 'vtr_iocp.lib' in line}
    bare = [name for name, line in over.items() if 'iocp_loopback_only' not in line]
    for name in bare:
        print(f'{name} links iocp without its guard')
    print(f'{len(over)} programs link iocp, {len(bare)} without its guard')
    return 1 if bare or not over else 0


if __name__ == '__main__':
    sys.exit(main())
