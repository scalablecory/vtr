#!/usr/bin/env python3
"""How often an image signals Hyper-V for a frame that it sends, when an answer has one frame,
when it has three, and for a stream. Two minutes, and never more than five. It counts and times
nothing, so it needs no quiet computer.

  hv_signals.py FOLDER          # FOLDER: a new one
  hv_signals.py FOLDER --read   # the table again, also of a run that was cut short

Build first: tools/check.py build -p kvm-x86_64 web_app_hyperv_test

It makes the disk itself, runs it as vtr-test through hv_traffic.py's Run, and asks with one
curl.exe at a time, each with one connection. Windows' typeperf counts beside it
(benchmarks/suite/count_runs.py): every hypercall of the machine, the signals among them, so a
number is the most that the signals can be. typeperf's files name this computer: they are not for
the repository.

No curl is begun after SECONDS of a phase. One asks at most PART times and stops at its first
failure, so a machine that is gone ends the phase; --max-time holds for each of its transfers,
and a call is given up after CALL seconds whatever it does.

It ends with 0 when each of the three was counted, else with 1, and with 3 after WHOLE seconds.
"""
import argparse
import json
import os
import pathlib
import statistics
import subprocess
import sys
import threading
import time
import types

ROOT = pathlib.Path(__file__).resolve().parents[2]
for each in 'benchmarks/suite', 'tools/hyperv':
    sys.path.insert(0, str(ROOT / each))
import count_runs  # noqa: E402
import hv_traffic  # noqa: E402

IMAGE = ROOT / 'build/kvm-x86_64/vtr/hyperv-x86_64/web_app_hyperv_test.img'
CALLS, SENT = count_runs.CALLS, count_runs.FRAMES[0]
SECONDS = 22  # of a phase: typeperf has gaps of a second or two between its files
PART, CALL, WHOLE = 15000, 30, 300
STREAM = 19  # chargen's port
TIME_IS_UP = 28  # curl's exit status, with which a stream ends here
PHASES = (('1 frame an answer', 80, '/?[1-%d]' % PART),
          ('3 frames an answer', 80, '/stats?[1-%d]' % PART),
          ('a stream (chargen)', STREAM, '/'))


def phase(machine, port, path):
    """Asks until SECONDS are over. What ended it, in a word or two."""
    over = time.monotonic() + SECONDS
    calls = 0
    while (left := over - time.monotonic()) > 1:
        if not machine.alive():
            return 'the machine is gone, after %d calls' % calls
        calls += 1
        seconds = int(left) if port == STREAM else 5
        command = hv_traffic.curl_command(
            machine.address, ('--http0.9', '--fail-early', '-o', 'NUL'), port, path, seconds)
        try:
            got = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True,
                                 check=False, cwd='/mnt/c/Windows', timeout=CALL)
        except subprocess.TimeoutExpired:
            return 'call %d was given up after %d s' % (calls, CALL)
        if got.returncode not in ((0, TIME_IS_UP) if port == STREAM else (0,)):
            return 'curl ended with %d at call %d: %s' % (
                got.returncode, calls, got.stderr.decode(errors='replace').strip()[:200])
    return '%d calls' % calls


def run(machine, folder):
    """All phases, counted meanwhile; their times go to marks.json."""
    ended, marks = threading.Event(), []
    beside = threading.Thread(target=count_runs.watch, args=(str(folder / 'host'), ended),
                              daemon=True)
    try:
        if not machine.wait('ready: vtr.local serving HTTP', 60):
            print('the image does not serve; its console:\n' + machine.console())
            return
        machine.address = machine.address or hv_traffic.address_of(machine.console())
        beside.start()
        time.sleep(3)
        for name, port, path in PHASES:
            began = time.time()
            how = phase(machine, port, path)
            marks.append([name, began, time.time()])
            (folder / 'marks.json').write_text(json.dumps(marks), encoding='utf-8')
            print('%s: %.0f s, %s' % (name, time.time() - began, how), flush=True)
    finally:
        ended.set()
        if beside.ident:
            beside.join(40)


def read(folder):
    """Prints the table. 0 when each phase was counted, else 1."""
    marks = folder / 'marks.json'
    if not marks.exists():
        print('no phase has ended')
        return 1
    said = count_runs.seconds_of(str(folder), 'host')
    print('%-20s %8s %12s %12s %18s' % ('', 'seconds', 'frames out', 'hypercalls',
                                        'calls for a frame'))
    counted = 0
    for name, began, over in json.loads(marks.read_text(encoding='utf-8')):
        # A line tells of the second before it; the first and last of a phase are not whole.
        some = [one for one in said if began + 2 < one['at'] < over - 1 and one[SENT] > 100]
        if not some:
            print('%-20s nothing was counted' % name)
            continue
        counted += 1
        print('%-20s %8d %12.0f %12.0f %18.3f' % (
            name, len(some), statistics.median(one[SENT] for one in some),
            statistics.median(one[CALLS] for one in some),
            statistics.median(one[CALLS] / one[SENT] for one in some)))
    return 0 if counted == len(PHASES) else 1


def give_up(folder):
    print('given up after %d s; what was counted is in %s (--read)' % (WHOLE, folder), flush=True)
    os._exit(3)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', type=pathlib.Path)
    parser.add_argument('--read', action='store_true')
    args = parser.parse_args(argv)
    folder = args.folder.resolve()
    if args.read:
        return read(folder)
    if folder.exists():
        sys.exit('%s is there already: --read tells it again' % folder)
    if not IMAGE.exists():
        sys.exit('no %s: build it first' % IMAGE)
    (folder / 'host').mkdir(parents=True)
    bound = threading.Timer(WHOLE, give_up, [folder])
    bound.daemon = True
    bound.start()
    disk = folder / 'image.vhdx'
    subprocess.run([sys.executable, ROOT / 'tools/image-builder/mkvhdx.py', IMAGE, disk],
                   check=True)
    machine = hv_traffic.Run(types.SimpleNamespace(image=disk, seconds=130, event=[]))
    try:
        run(machine, folder)
        return read(folder)
    finally:
        sys.stdout.flush()
        machine.process.communicate(timeout=150)  # it goes by itself when its time is up
        disk.unlink()


if __name__ == '__main__':
    sys.exit(main())
