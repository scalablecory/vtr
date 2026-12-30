#!/usr/bin/env python3
"""Repeatable, bounded VTune hardware profiling; logs stay in build/vtune.

doctor checks the executable and kernel permissions. bench fixes the iterations and
requires a filter selecting exactly one vtr benchmark. run accepts an explicit workload
argv. Both pin the workload, warm up, take the machine lock and save hardware hotspots
with stacks. show reads a bounded view of saved reports without rerunning VTune.
"""
import argparse
import csv
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading
import time

import lock
import vtune_support as support

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_VTUNE = '/opt/intel/oneapi/vtune/2025.1/bin64/vtune'
FIXED_ENV = {'LC_ALL': 'C', 'TZ': 'UTC', 'OMP_NUM_THREADS': '1', 'PYTHONHASHSEED': '0'}


def executable(value):
    found = shutil.which(value)
    if not found:
        raise ValueError(f'executable not found: {value}')
    return str(Path(found).resolve())


def vtune_path(value):
    # Prefer the version tested on Haswell over the mutable oneAPI latest symlink.
    return executable(value or os.environ.get('VTR_VTUNE') or
                      (DEFAULT_VTUNE if Path(DEFAULT_VTUNE).exists() else 'vtune'))


def positive(value):
    number = float(value)
    if not math.isfinite(number) or number <= 0:
        raise argparse.ArgumentTypeError('must be finite and positive')
    return number


def count(value):
    number = int(value)
    if not 1 <= number <= 100:
        raise argparse.ArgumentTypeError('must be between 1 and 100')
    return number


def doctor(args):
    path = vtune_path(args.vtune)
    version = subprocess.run([path, '--version'], capture_output=True, text=True, timeout=20)
    if version.returncode:
        raise ValueError('VTune --version failed: ' + version.stderr[-200:])
    print(version.stdout.strip()[:300])
    info = support.machine(min(os.sched_getaffinity(0)))
    print(json.dumps(info, sort_keys=True))
    print('Hardware collection is verified by bench/run, not by this permission check.')
    return 0


def workload(args):
    if args.sub == 'bench':
        if not args.filter.strip() or args.iterations <= 0:
            raise ValueError('bench needs a nonempty filter and positive fixed iterations')
        return [executable(args.binary), '--filter', args.filter,
                '--iterations', str(args.iterations), '--cpu', str(args.cpu)]
    cmd = args.command[1:] if args.command[:1] == ['--'] else args.command
    if not cmd:
        raise ValueError('run requires an explicit workload after --')
    return [executable(cmd[0]), *cmd[1:]]


def sample_load(stop, samples):
    while not stop.is_set():
        samples.append({'time': time.time(), 'load': lock.load(),
                        'builders': lock.builders()})
        stop.wait(1)


def collect(args, output, manifest, env):
    cmd = manifest['workload']
    pinned = [executable('taskset'), '-c', str(args.cpu), *cmd]
    with (output / 'lock.log').open('w') as log:
        with lock.measuring('vtune ' + args.label, args.max_load, args.wait, out=log) as info:
            manifest['lock'] = info
            samples, stop = [], threading.Event()
            thread = threading.Thread(target=sample_load, args=(stop, samples), daemon=True)
            thread.start()
            try:
                env['VTR_PERF_LOCK'] = 'held, load %.2f at start' % info['load_start']
                perform(args, output, manifest, env, pinned)
            finally:
                stop.set()
                thread.join()
                support.save(output / 'load.json', samples)


def checked(argv, directory, stem, args, env):
    result = support.execute(argv, directory, stem, args.timeout, env, args.cwd)
    support.save(directory / (stem + '.json'), result)
    if result['returncode']:
        raise ValueError(f'{stem} exited {result["returncode"]}; see {directory}/{stem}.stderr')
    return result


def perform(args, output, manifest, env, pinned):
    if args.sub == 'bench':
        probe = pinned.copy()
        probe[probe.index('--iterations') + 1] = '0'
        checked(probe, output, 'selection', args, env)
        text = (output / 'selection.stdout').read_text()
        names = re.findall(r'^\s*(\S.*?)\s{2,}\d+ iters', text, re.M)
        if len(names) != 1:
            raise ValueError(f'filter selected {len(names)} benchmarks; require exactly one')
        manifest['benchmark'] = names[0]
    checked(pinned, output, 'warmup', args, env)
    for index in range(1, args.runs + 1):
        directory = output / f'run-{index:02d}'
        directory.mkdir()
        run = {'index': index}
        manifest['runs'].append(run)
        collector = [manifest['vtune'], '-return-app-exitcode',
                     '-collect', 'hotspots', '-knob', 'sampling-mode=hw',
                     '-knob', 'enable-stack-collection=true', '-knob', 'sampling-interval=1',
                     '-result-dir', str(directory / 'result'), '--', *pinned]
        run['collection'] = checked(collector, directory, 'collection', args, env)
        with (directory / 'collection.stderr').open(errors='replace') as stream:
            run['warnings'] = [line.strip()[:240] for line in stream if 'Warning:' in line][:8]
        for kind, report in reports(manifest['vtune'], directory,
                                    Path(manifest['workload'][0]).name):
            checked(report, directory, kind, args, env)
            (directory / (kind + '.csv')).write_bytes(
                (directory / (kind + '.stdout')).read_bytes())
        run['metrics'] = support.read_summary(directory / 'summary.csv')
        support.validate_hotspots(directory / 'hotspots.csv')
        support.save(output / 'manifest.json', manifest)


def reports(vtune, directory, program):
    """[(kind, command)] for a result in `directory`, of the processes of that name alone: Perf
    collects the whole system."""
    common = [vtune, '-report', 'KIND', '-r', str(directory / 'result'), '-format', 'csv',
              '-csv-delimiter', 'comma', '-filter', f'process={program}']
    more = {'summary': ['-report-knob', 'show-issues=false'], 'hotspots': ['-limit', '1000']}
    return [(kind, [kind if word == 'KIND' else word for word in common] + its)
            for kind, its in more.items()]


def watching(vtune, pid, program, seconds, directory):
    """[(name, command)] that profile a program which runs already, in their order."""
    return [('collection', [vtune, '-collect', 'hotspots', '-knob', 'sampling-mode=hw',
                            '-knob', 'enable-stack-collection=true', '-knob',
                            'sampling-interval=1', '-target-pid', str(pid), '-duration',
                            str(seconds), '-result-dir', str(directory / 'result')]),
            *reports(vtune, directory, program)]


def watch(vtune, pid, program, seconds, directory, over=lambda: None):
    """({'seconds': of processor time, ...}, [(function, seconds, module)] with the longest
    first) of a running program, whatever processors it has; the raw result stays. `over` is
    called when nothing more is collected."""
    for name, command in watching(vtune, pid, program, seconds, directory):
        done = support.execute(command, directory, name, seconds + 120,
                               dict(os.environ, **FIXED_ENV), directory)
        if done['returncode']:
            raise ValueError(f'VTune: {name} exited {done["returncode"]}; '
                             f'see {directory}/{name}.stderr')
        if name == 'collection':
            over()
    support.validate_hotspots(directory / 'hotspots.stdout')
    metrics = support.read_summary(directory / 'summary.stdout')
    with (directory / 'hotspots.stdout').open(newline='') as stream:
        functions = [(row['Function'], float(row['CPU Time'] or 0), row.get('Module') or '')
                     for row in csv.DictReader(stream)]
    return dict(metrics, seconds=float(metrics['CPU Time'])), sorted(
        functions, key=lambda each: -each[1])


def capture(args):
    if not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_.-]{0,63}', args.label):
        raise ValueError('label must be 1..64 letters, digits, dots, underscores or hyphens')
    if args.cpu not in os.sched_getaffinity(0):
        raise ValueError('CPU is outside this process affinity')
    cmd, vtune = workload(args), vtune_path(args.vtune)
    args.cwd = str(Path(args.cwd).resolve())
    output = Path(args.output).resolve() / args.label
    env = dict(os.environ, **FIXED_ENV)
    for pair in args.env:
        key, sep, value = pair.partition('=')
        if not sep or not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', key):
            raise ValueError('--env requires KEY=VALUE')
        env[key] = value
    inputs = [Path(p).resolve(strict=True) for p in args.input]
    output.mkdir(parents=True, exist_ok=False)
    manifest = {'schema': 1, 'status': 'running', 'workload': cmd, 'vtune': vtune,
                'cwd': args.cwd, 'runs': [], 'started': time.time(),
                'settings': vars(args), 'machine': support.machine(args.cpu),
                'environment': {k: env.get(k) for k in sorted(
                    set(FIXED_ENV) | {p.partition('=')[0] for p in args.env} |
                    {'PATH', 'LD_LIBRARY_PATH', 'LD_PRELOAD'})}}
    try:
        manifest['source'] = support.snapshot(ROOT, output, cmd[0], inputs,
                                              Path(args.build_dir).resolve())
        manifest['vtune_sha256'] = support.digest(vtune)
        checked([vtune, '--version'], output, 'version', args, env)
        support.save(output / 'manifest.json', manifest)
        collect(args, output, manifest, env)
        for filename, expected in manifest['source']['files'].items():
            if support.digest(filename) != expected:
                raise ValueError(f'input changed during collection: {filename}')
        manifest['machine_after'] = support.machine(args.cpu)
        manifest['status'] = 'complete'
    except (Exception, KeyboardInterrupt) as error:
        manifest['status'] = 'refused' if isinstance(error, lock.Busy) else 'failed'
        manifest['error'] = f'{type(error).__name__}: {error}'
    finally:
        manifest['finished'] = time.time()
        support.save(output / 'manifest.json', manifest)
    support.show(output, 5)
    return 0 if manifest['status'] == 'complete' else (75 if manifest['status'] == 'refused' else 1)


def parser():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--vtune', help='executable override (or VTR_VTUNE)')
    sub = ap.add_subparsers(dest='sub', required=True)
    sub.add_parser('doctor')
    for name in ('run', 'bench'):
        p = sub.add_parser(name)
        p.add_argument('label')
        p.add_argument('--cpu', type=int, required=True)
        p.add_argument('--output', default=str(ROOT / 'build/vtune'))
        p.add_argument('--cwd', default=str(ROOT))
        p.add_argument('--build-dir', default=str(ROOT / 'build/linux-clang'))
        p.add_argument('--input', action='append', default=[], help='hash workload input file')
        p.add_argument('--env', action='append', default=[], help='record and set KEY=VALUE')
        p.add_argument('--runs', type=count, default=3)
        p.add_argument('--timeout', type=positive, default=120, help='seconds per subprocess')
        p.add_argument('--max-load', type=positive, default=1.0)
        p.add_argument('--wait', type=positive, default=30)
        if name == 'bench':
            p.add_argument('--binary', required=True)
            p.add_argument('--filter', required=True)
            p.add_argument('--iterations', type=int, required=True)
    # REMAINDER would swallow run's options after label. Split at -- in main instead.
    show = sub.add_parser('show')
    show.add_argument('directory', type=Path)
    show.add_argument('--top', type=count, default=10)
    return ap


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    split = argv.index('--') if '--' in argv else len(argv)
    args = parser().parse_args(argv[:split])
    args.command = argv[split + 1:]
    try:
        if args.sub == 'doctor':
            return doctor(args)
        if args.sub == 'show':
            return support.show(args.directory, args.top)
        return capture(args)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f'vtune: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
