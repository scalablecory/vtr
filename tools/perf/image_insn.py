"""`insn.py --image ELF`: the instructions that a microcontroller image executes under QEMU,
from its reset to its exit, by function. QEMU's `hotblocks` plugin counts each block of code
that it translated and how often the block ran; a block belongs to the function that holds its
first instruction, so a function inlined into another counts as the other. A block that an
interrupt or a fault cut short counts whole: 331 instructions in 3.2 billion."""
import bisect
import glob
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
import qemu_run  # noqa: E402

LIMIT = 300  # seconds
BLOCK = re.compile(r'0x([0-9a-f]+), \d+, (\d+), (\d+)$')
COMMANDS = {40: qemu_run.qemu_command_cortex_m, 243: qemu_run.qemu_command_riscv32}


class Failed(Exception):
    pass


def command_of(image):
    """QEMU's command line for the image, by the processor its ELF header names."""
    try:
        with open(image, 'rb') as f:
            head = f.read(20)
    except OSError as e:
        raise Failed(str(e))
    make = COMMANDS.get(int.from_bytes(head[18:20], 'little'))
    if head[:5] != b'\x7fELF\x01' or not make:
        raise Failed('%s is no 32-bit Arm or RISC-V ELF: only those images boot from one' % image)
    return make(image)


def plugin():
    """The path of libhotblocks.so: `make install` leaves the plugins in QEMU's build tree."""
    prefix = os.environ.get('VTR_QEMU_PREFIX') or qemu_run.PINNED_QEMU
    source = os.environ.get('VTR_QEMU_SRC') or os.path.expanduser(
        '~/.local/src/' + os.path.basename(prefix))
    places = [os.path.join(source, 'build', 'contrib', 'plugins'),
              *glob.glob(os.path.join(prefix, 'lib', '**', 'plugins'), recursive=True)]
    for place in places:
        path = os.path.join(place, 'libhotblocks.so')
        if os.path.exists(path):
            return path
    raise Failed('no libhotblocks.so in %s: tools/qemu/build-qemu.sh builds it there with QEMU '
                 '(VTR_QEMU_SRC names another source directory)' % places[0])


def functions(image):
    """(start addresses, names) of the image's functions, by address."""
    text = subprocess.run(['llvm-nm-20', '-n', '-C', '--defined-only', image],
                          capture_output=True, text=True, check=True).stdout
    found = {}
    for line in text.splitlines():
        at, kind, name = line.split(' ', 2)
        if kind in 'tTwW':
            found[int(at, 16) & ~1] = re.sub(r' \(\.[\w.]+\)$', '', name)  # GCC's clones
    return list(found), list(found.values())


def by_function(report, starts, names):
    """{function: instructions} of the plugin's report."""
    costs = {}
    for m in filter(None, map(BLOCK.match, report.splitlines())):
        i = bisect.bisect_right(starts, int(m.group(1), 16) & ~1) - 1
        name = names[i] if i >= 0 else '(no function)'
        costs[name] = costs.get(name, 0) + int(m.group(2)) * int(m.group(3))
    return costs


def measure(image):
    """{function: instructions} of one run of the image; Failed when it does not end well."""
    with tempfile.TemporaryDirectory(prefix='insn-image.') as tmp:
        log = os.path.join(tmp, 'blocks')
        cmd = command_of(image) + ['-icount', 'shift=0', '-plugin',
                                   plugin() + ',limit=0,inline=true', '-d', 'plugin', '-D', log]
        try:
            run = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True,
                                 errors='replace', timeout=LIMIT)
        except subprocess.TimeoutExpired:
            raise Failed('%s did not end in %d s' % (image, LIMIT))
        if run.returncode != qemu_run.SUCCESS:
            raise Failed('%s ended with status %d, not %d:\n%s' % (
                image, run.returncode, qemu_run.SUCCESS, (run.stdout + run.stderr)[-2000:]))
        with open(log, encoding='utf-8') as f:
            costs = by_function(f.read(), *functions(image))
    if not costs:
        raise Failed('the plugin counted nothing')
    return costs


def show(image, most):
    """Prints the `most` functions that cost most, a line for the rest, and the total."""
    costs = measure(image)
    total = sum(costs.values())
    rows = sorted(costs.items(), key=lambda c: (-c[1], c[0]))
    print('%s: %s instructions from reset to exit' % (os.path.basename(image),
                                                      format(total, ',')))
    rest = sum(n for _, n in rows[most:])
    for name, n in rows[:most] + ([('(the rest)', rest)] if rest else []):
        print('  %15s %5.1f%%  %s' % (format(n, ','), 100 * n / total, name[:120]))
