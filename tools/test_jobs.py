"""The tests of one `check.py test`, several at a time.

Each test has a ctest of its own (`ctest -R ^NAME$ -V`) and not a share of one `ctest -jN`: so
it has a log, a time limit, a peak of memory and a supervisor that ends all it started, each of
its own. That is no reason to run them one after another: the tiers run the same tests eight at
a time, so their ports, namespaces and files do not clash.

Two things that one ctest would see to are done here. ctests that know nothing of each other
hold no RESOURCE_LOCK and order no fixture, so a test with such a property runs alone, after the
others, as one labelled `quiet` does, which measures real time. And each ctest rewrites the
tree's record of test times (CTestCostData.txt, which tools/ci/cost.py reads) as it found it, so
those that end together lose each other's lines: `keep_costs` writes them all at the end.

The tests of two presets run beside each other too (tools/preset_runs.py): "alone" is alone of
both."""
from concurrent.futures import ThreadPoolExecutor, wait
import os
import sys

import preset_runs
import processors
import ctest_out

MOST = 8  # as CMakePresets.json's test presets and cost.JOBS
ALONE = ('RESOURCE_LOCK', 'RUN_SERIAL', 'FIXTURES_SETUP', 'FIXTURES_REQUIRED',
         'FIXTURES_CLEANUP', 'DEPENDS')
ALONE_LABELS = {'quiet', 'interop-runner'}
HEARD = 1  # seconds until a signal is heard, at the latest


def jobs(asked=None):
    """How many tests run at a time: `asked` (--jobs), else what the caller gave ctest or the
    build in the environment, else MOST or the processors when these are fewer."""
    for name in ('CTEST_PARALLEL_LEVEL', 'CMAKE_BUILD_PARALLEL_LEVEL'):
        value = os.environ.get(name, '')
        if not asked and value.isdigit():
            asked = int(value)
    return asked or min(MOST, processors.usable())


def labels(props):
    found = props.get('LABELS') or []
    return set(found.split(';') if isinstance(found, str) else found)


def alone(props):
    return any(props.get(p) for p in ALONE) or bool(labels(props) & ALONE_LABELS)


def out_of_time(props, out):
    """Whether a QEMU test that ran beside others ran out of its time: under load a guest can,
    and it runs again alone before it counts (as in tools/ci/run.py)."""
    return 'qemu' in labels(props) and [w for _, w in ctest_out.failed_tests(out)] == ['Timeout']


def run_all(build_dir, tests, most, run, tell, room=preset_runs.NoRoom()):
    """Runs `tests`, [(name, (command, properties))], `most` at a time: `run(test)` in a thread
    of its own gives (status, output, seconds, ...), and `tell(test, that)` prints it, in the
    order of `tests` but for those that run alone, last; what each `tell` gave. In `room` are the
    tests and builds of other presets, which one that runs alone does not meet either."""
    def beside(test):
        with room.one():
            return run(test)
    statuses, before, times = [], read_costs(build_dir), {}
    last = [t for t in tests if alone(t[1][1])]
    pool = ThreadPoolExecutor(most)
    try:
        running = [(t, pool.submit(beside, t)) for t in tests if t not in last]
        for t, future in running:
            # A signal that comes just before a wait without an end is not heard before that ends.
            while not wait([future], HEARD).done:
                pass
            result = future.result()
            if out_of_time(t[1][1], result[1]):
                print('[note] %s ran out of time beside the other tests: again, alone' % t[0],
                      flush=True)
                last.append(t)
                continue
            times[t[0]] = result[2]
            statuses.append(tell(t, result))
            sys.stdout.flush()
        for t in last:
            with room.alone():
                result = run(t)
            times[t[0]] = result[2]
            statuses.append(tell(t, result))
    except (KeyboardInterrupt, RuntimeError) as e:
        # One that comes while a thread starts can leave Python's wait for it as `release unlocked
        # lock`, with the interrupt as its context.
        if not isinstance(e, KeyboardInterrupt) and not isinstance(
                e.__context__, KeyboardInterrupt):
            raise
        # A thread cannot be interrupted, and the pool would wait for each. When this process
        # goes, the supervisor over each test ends it (tools/mutate/contain.py).
        keep_costs(build_dir, before, times)
        print('test: interrupted')
        sys.stdout.flush()
        os._exit(130)
    finally:
        pool.shutdown(cancel_futures=True)
    keep_costs(build_dir, before, times)
    return statuses


def cost_file(build_dir):
    return os.path.join(build_dir, 'Testing', 'Temporary', 'CTestCostData.txt')


def read_costs(build_dir):
    """{test: (runs, mean seconds)} of the tree's record."""
    costs = {}
    try:
        with open(cost_file(build_dir), encoding='utf-8') as f:
            for line in f:
                if line.startswith('---'):
                    break
                name, runs, mean = line.split()
                costs[name] = int(runs), float(mean)
    except (OSError, ValueError):
        pass  # what was read before a line that ctests wrote together
    return costs


def keep_costs(build_dir, before, times):
    """Writes the record with `before` (read_costs) and one run more of each of `times`,
    {test: seconds}. ctest's list of failed tests, below `---`, is for its --rerun-failed,
    which nothing here uses."""
    costs = dict(before)
    for name, secs in times.items():
        runs, mean = before.get(name, (0, 0.0))
        costs[name] = runs + 1, (mean * runs + secs) / (runs + 1)
    path = cost_file(build_dir)
    if times and os.path.isdir(os.path.dirname(path)):
        with open(path + '.new', 'w', encoding='utf-8') as f:
            f.writelines('%s %d %g\n' % (n, r, m) for n, (r, m) in costs.items())
            f.write('---\n')
        os.replace(path + '.new', path)
