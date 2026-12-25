"""The WSL half of the hardware counter runner (runner.ps1), for uprof.py. Decision 0223.

recording() has the installed, elevated runner count while its body runs the program, which
is not elevated. totals() checks what came back and adds up the program's threads. table()
is what to read of several runs. SETS are the groups of counters that --counters takes.
"""
import contextlib
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import time
import xml.etree.ElementTree

SCHTASKS = '/mnt/c/Windows/System32/schtasks.exe'
RUNNER = Path('/mnt/c/Program Files/vtr-counters')
TASK = r'\vtr\counters-runner'
REG = '/mnt/c/Windows/System32/reg.exe'
KEY = r'HKLM\SYSTEM\CurrentControlSet\Control\WMI\ProfileSource'
HERE = Path(__file__).resolve().parent / 'counters'
# Each is one run of the program, since the processor has six counters. Instructions are in
# every set: the rates are of them. .claude/skills/profile-uprof/counters.md says what each
# name counts. `windows` needs no events of ours in the registry.
SETS = {
    'core': ('AMD_CYCLES', 'AMD_INSTRUCTIONS', 'AMD_BRANCHES', 'AMD_BRANCH_MISPREDICTS',
             'AMD_LOADS_STORES', 'AMD_DEMAND_FILLS'),
    'memory': ('AMD_INSTRUCTIONS', 'AMD_DEMAND_FILLS', 'AMD_DEMAND_FILLS_DRAM',
               'AMD_L2_DATA_MISSES', 'AMD_DTLB_MISSES', 'AMD_DTLB_WALKS'),
    'fills': ('AMD_INSTRUCTIONS', 'AMD_DC_FILLS', 'AMD_DC_FILLS_L2', 'AMD_DC_FILLS_L3',
              'AMD_DC_FILLS_OTHER_CCX', 'AMD_DC_FILLS_DRAM'),
    'windows': ('TotalCycles', 'InstructionRetired', 'BranchInstructions',
                'BranchMispredictions', 'DcacheAccesses', 'DcacheMisses'),
}
CHOSEN = 'chosen'  # the set that --counter makes
INSTRUCTIONS = ('AMD_INSTRUCTIONS', 'InstructionRetired')
# Label, part, whole, and whether to show a percentage.
RATIOS = (('instructions a cycle', 'AMD_INSTRUCTIONS', 'AMD_CYCLES', False),
          ('instructions a cycle', 'InstructionRetired', 'TotalCycles', False),
          ('branches mispredicted', 'AMD_BRANCH_MISPREDICTS', 'AMD_BRANCHES', True),
          ('branches mispredicted', 'BranchMispredictions', 'BranchInstructions', True),
          ('demand fills from memory', 'AMD_DEMAND_FILLS_DRAM', 'AMD_DEMAND_FILLS', True),
          ('fills from memory', 'AMD_DC_FILLS_DRAM', 'AMD_DC_FILLS', True))
START_S = 30  # for the runner to compile its reader and start the trace
READ_S = 120  # for it to stop the trace and read it
SECONDS_MAX = 600  # that the runner records
OLD_STOP_S = 3600


def start_task():
    subprocess.run([SCHTASKS, '/run', '/tn', TASK], cwd='/mnt/c', check=True, timeout=30,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)


def wsl_path(windows):
    return Path(subprocess.check_output(['wslpath', '-u', windows], text=True).strip())


def installed(runner):
    return (runner / 'config.json').is_file()


def runner_state(runner):
    if not installed(runner):
        return 'not installed'
    kept, ours = (hashlib.sha256((folder / 'runner.ps1').read_bytes()).digest()
                  for folder in (runner, HERE))
    return 'installed' if kept == ours else 'installed, but not the runner.ps1 of this checkout'


def defined():
    """{name: (event, unit)} of the events that zen3.wprp enters."""
    tree = xml.etree.ElementTree.parse(HERE / 'zen3.wprp')
    return {e.get('Name'): (int(e.get('Event'), 16), int(e.get('Unit'), 16))
            for e in tree.iter('ProfileSource')}


def registry_text():
    """Empty when there is no such key."""
    return subprocess.run([REG, 'query', KEY, '/s'], cwd='/mnt/c', stdin=subprocess.DEVNULL,
                          capture_output=True, text=True, timeout=30).stdout


def registered():
    """{name: (event, unit)} of the events that Windows keeps."""
    found = {}
    for block in re.split(r'\n(?=HKEY_)', registry_text().replace('\r', '')):
        values = dict(re.findall(r'^ +(\w+) +REG_DWORD +(0x[0-9a-f]+)', block, re.M))
        if 'Event' in values:
            name = block.strip().splitlines()[0].rpartition('\\')[2]
            found[name] = int(values['Event'], 16), int(values.get('Unit', '0'), 16)
    return found


def wrong_events(names):
    """Of `names`, those of ours that Windows does not keep as zen3.wprp has them."""
    ours, kept = defined(), registered()
    return [n for n in names
            if n.startswith('AMD_') and (n not in ours or kept.get(n) != ours[n])]


def require(runner, seconds, sets):
    if not installed(runner):
        raise ValueError('the counter runner is not installed '
                         '(.claude/skills/profile-uprof/setup.md)')
    if seconds > SECONDS_MAX:
        raise ValueError(f'the counter runner records {SECONDS_MAX} s at most')
    for label, names in sets.items():
        if not 1 <= len(set(names)) == len(names) <= 6:
            raise ValueError(f'{label}: one to six different counters go in one run')
        wrong = wrong_events(names)
        if wrong:
            raise ValueError('not in the registry as tools/perf/counters/zen3.wprp has it: '
                             + ', '.join(wrong) + ' (.claude/skills/profile-uprof/setup.md)')


def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def modified(path):
    return path.stat().st_mtime_ns if path.exists() else None


def wait_for(done, seconds, what):
    deadline = time.monotonic() + seconds
    while not done():
        if time.monotonic() > deadline:
            raise ValueError(f'the counter runner did not {what} in {seconds} s')
        time.sleep(0.05)


@contextlib.contextmanager
def recording(runner, program, names, seconds, saved):
    """Counts `program` (a file name) while the body runs; the result is copied to `saved`."""
    inbox = wsl_path(load(runner / 'config.json')['inbox'])
    inbox.mkdir(parents=True, exist_ok=True)
    for old in inbox.glob('*.stop'):  # left by failures: see below
        if time.time() - old.stat().st_mtime > OLD_STOP_S:
            old.unlink()
    name = f'c{time.time_ns() // 1000000}-{os.getpid()}'
    out, stop = runner / 'out', inbox / (name + '.stop')
    result, refused = out / name / 'result.json', out / 'result.json'
    before = modified(refused)  # a refused request has no folder of its own
    part = inbox / 'request.part'
    part.write_text(json.dumps({'id': name, 'program': program, 'counters': list(names),
                                'seconds': math.ceil(seconds)}))
    part.replace(inbox / 'request.json')

    def started():
        for path in (result, refused):
            if path.exists() and (path == result or modified(path) != before):
                raise ValueError('the counter runner: ' + load(path)['error'])
        return (out / name / 'started').exists()

    # After a failure the stop file stays, for a runner that has yet to look for it.
    try:
        start_task()
        wait_for(started, START_S, 'start')
        yield
    finally:
        stop.touch()
    wait_for(result.exists, READ_S, 'finish')
    stop.unlink()
    shutil.copyfile(result, saved)


def totals(saved, folder):
    """{counter: count} of the threads whose program is in `folder` (a Windows path)."""
    result = load(saved)
    if not result['ok']:
        raise ValueError('the counter runner: ' + result['error'])
    if result['ended'] != 'stopped':
        raise ValueError('the counter runner stopped before the program ended: ' + result['ended'])
    # The kernel names a volume where a path has its drive: \Device\HarddiskVolume3\Users.
    tail = folder[2:].lower().rstrip('\\')
    threads = [t for t in result['threads']
               if t['image'].lower().rpartition('\\')[0].endswith(tail)]
    counts = [sum(t['counts'][i] for t in threads) for i in range(len(result['counters']))]
    if not threads or not any(counts):
        raise ValueError('nothing was counted for the program')
    return dict(zip(result['counters'], counts))


def table(label, runs, iterations):
    """Lines for one set: the median of `runs` ({name: count} each), that of one iteration
    when their number is known, per 1000 instructions, and how far the runs are apart."""
    middle = {name: statistics.median(run[name] for run in runs) for name in runs[0]}
    base = next((middle[name] for name in INSTRUCTIONS if middle.get(name)), 0)
    lines = [f'{label + ", median of " + str(len(runs)):32}{"count":>16}{"/op":>12}'
             f'{"/1000 instr":>13}{"spread":>9}']
    for name, count in middle.items():
        values = [run[name] for run in runs]
        spread = f'{(max(values) - min(values)) / count:.1%}' if count else '-'
        lines.append(f'  {name:30}{count:16.0f}'
                     f'{f"{count / iterations:.4g}" if iterations else "-":>12}'
                     f'{f"{1000 * count / base:.4g}" if base else "-":>13}{spread:>9}')
    for said, part, whole, percent in RATIOS:
        if middle.get(whole) and part in middle:
            ratio = middle[part] / middle[whole]
            lines.append(f'  {said:30}{f"{ratio:.3%}" if percent else f"{ratio:.2f}":>16}')
    return lines
