"""`winvm.py --home FOLDER link TARGET`: a program of the preset windows-clang, linked once more for
the test machine alone, where it may listen beyond loopback.

Every Windows program of the tree is linked with a guard that ends it when it would let another
computer in, so that Windows' firewall never asks the person at the screen. Here that guard's
object is left out and only_here.cpp stands in its place, which ends the program on any computer
but the test machine. The build's own program is not touched: this one is in FOLDER/programs, and
nothing here starts it."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import linked  # noqa: E402  the commands of the program

GUARD = 'iocp_loopback_only.cpp'
HERE = Path(__file__).resolve().parent / 'only_here.cpp'
MAKER = 'QEMU'


class Refused(Exception):
    """No such program is made, and why."""


def folder(home):
    """Where the programs go: in `home`, which no checkout holds, so that no build, test or commit
    of one can take such a program for its own."""
    home = Path(os.path.realpath(home))
    for above in (home, *home.parents):
        if (above / '.git').exists():
            raise Refused(f'{home} is in the checkout {above}: --home has to be outside of any')
    return home / 'programs'


def run(words, where, what):
    done = subprocess.run(words, cwd=where, capture_output=True, text=True, check=False)
    if done.returncode:
        raise Refused(f'{what}:\n{(done.stderr or done.stdout).strip()[-2000:]}')


def link(home, build, target, computer):
    """Makes the program of `target`, which is built in `build`, and returns its path."""
    into = folder(home)
    try:
        program = linked.Program(str(build), target)
        guards = [o for o in program.objects
                  if os.path.basename(program.units[o]['file']) == GUARD]
        if len(guards) != 1:
            raise Refused(f'{target} is linked without the guard against listening beyond '
                          f'loopback, so it can go to the machine as it is: '
                          f'{Path(build) / program.output}')
        unit = program.units[guards[0]]
        into.mkdir(parents=True, exist_ok=True)
        out = into / f'{target}.test-machine-only.exe'
        out.unlink(missing_ok=True)
        with tempfile.TemporaryDirectory(dir=into) as scratch:
            mine = str(Path(scratch) / 'only_here.obj')
            run([*program.compile(unit), f'-DCOMPUTER=L"{computer}"', f'-DMAKER=L"{MAKER}"', '-c',
                 str(HERE), '-o', mine], unit['directory'], f'{HERE.name} does not compile')
            run(program.link(str(out), {guards[0]: mine}), program.dir,
                f'{target} does not link without the guard (a test that steers the guard cannot)')
    except linked.Unknown as why:
        raise Refused(str(why)) from why
    return out
