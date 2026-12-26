"""Checks that each program of a Windows build links the guards of what it stands on.

guarded_programs.py BUILD: reads BUILD/build.ninja, starts nothing. The guards
(hal/windows/iocp/tests/iocp_loopback_only.cpp and
hal/windows/x509-windows/tests/x509_windows_own_engine.cpp) end a program that would let
another computer in, or ask this one for a certificate chain; CMake adds them
(cmake/vtr.cmake, _vtr_guard_network), and a program that it forgets says nothing about it.
"""
from pathlib import Path
import sys

# A component's library, and the guard of each program that links it.
GUARDS = {'iocp': 'iocp_loopback_only', 'x509_windows': 'x509_windows_own_engine'}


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
    failed = False
    for library, guard in GUARDS.items():
        over = {name: line for name, line in programs(ninja).items()
                if f'vtr_{library}.lib' in line}
        bare = [name for name, line in over.items() if guard not in line]
        for name in bare:
            print(f'{name} links {library} without its guard')
        print(f'{len(over)} programs link {library}, {len(bare)} without its guard')
        failed = failed or bool(bare) or not over
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
