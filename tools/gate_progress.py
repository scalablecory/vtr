"""What `check.py gate` says while it runs: a line as each step starts, why it stopped and
which steps it then never reached, and where the time went."""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate_reach  # noqa: E402  the interop runner's label and preset


def seconds(secs):
    """'12.3 s', or '4 min 05 s' from two minutes up."""
    return '%.1f s' % secs if secs < 120 else '%d min %02d s' % divmod(round(secs), 60)


class Progress:
    """The steps of one gate. `plan` names them in their order; `start` ends the step before.
    A step that is never started is either left out with a reason (`leave_out`, after the
    gate's own `[skip]` line) or not run (`not_run`), which no gate may end without saying."""

    def __init__(self, plan=(), keep_going=False, now=time.monotonic):
        self.left = list(plan)
        self.total = len(self.left)
        self.keep_going = keep_going
        self.stopped = None  # why, once a failure stopped the gate
        self.always = False  # whether it does so with keep_going too
        self.took = []  # [(step, seconds)] of the steps that ended
        self.loads = {}  # {step: the machine's load as it ended}
        self.presets = {}  # {preset: [seconds building, seconds testing]}
        # Of the component whose steps run now: {step that passed: (build tree, the targets it
        # built, the names of its tests)}.
        self.built = {}
        self.watch = None  # a gate_watch.Watch, which says what takes too long meanwhile
        self.skips = []  # of each step that failed only by skips: (known here, the others)
        self.ran = {}  # {component: the names of its tests that ran, on any preset}
        self.left_out = {}  # {component: {test: {preset: why it did not run there}}}
        self._now = now
        self._begun = now()
        self._running = None  # (step, when it started)

    def start(self, step):
        """Says that `step` starts, before anything of it is printed."""
        self.end()
        if step in self.left:
            self.left.remove(step)
        self._running = (step, self._now())
        # Flushed: a gate runs in the background, its output a file someone reads meanwhile.
        print('[run] %s (step %d of %d, %s in)' % (
            step, self.total - len(self.left), self.total,
            seconds(self._now() - self._begun)), flush=True)

    def end(self):
        if self._running:
            step, since = self._running
            self.took.append((step, self._now() - since))
            self.loads[step] = os.getloadavg()[1]  # the last 5 minutes', the step among them
            self._running = None

    def add(self, steps):
        """Steps that were thought to need no run, and do."""
        self.left += steps
        self.total += len(steps)

    def leave_out(self, step):
        """`step` does not apply, which the gate has said: it is not one that did not run."""
        if step in self.left:
            self.left.remove(step)
            self.total -= 1

    def stop(self, why, always=False):
        """A failure after which the other steps are not worth their time (a lint finding, a
        build that fails), unless the gate was asked to go on. `always`: one that was found in
        seconds, which ends that gate too."""
        if self.stopped is None and (always or not self.keep_going):
            self.stopped, self.always = why, always

    def spent(self, preset, building, testing):
        times = self.presets.setdefault(preset, [0.0, 0.0])
        times[0] += building
        times[1] += testing

    def tested(self, component, preset, ran, left_out):
        """The tests of a component that ran on `preset`, and those left out: {test: why}."""
        self.ran.setdefault(component, set()).update(ran)
        for test, why in left_out.items():
            self.left_out.setdefault(component, {}).setdefault(test, {})[preset] = why

    def complete(self, component, preset):
        """Whether a pass on `preset` stands for the component's tests there: none was left out
        but the interop runner's cases, for which the gate's record has a label of its own."""
        return not any(preset in on and not on[preset].startswith(gate_reach.INTEROP)
                       for on in self.left_out.get(component, {}).values())

    def missing(self, component, elsewhere=()):
        """(how many tests of `component` ran on no preset of this gate, the lines that name
        them with the reason). `elsewhere`: [(preset, its tests)] that only presets have which
        the gate does not run."""
        ran, groups = self.ran.get(component, set()), {}
        for test, on in self.left_out.get(component, {}).items():
            if test not in ran:
                # An interop case is left out on all presets but one, whose reason says more.
                preset = gate_reach.INTEROP_PRESET if gate_reach.INTEROP_PRESET in on else \
                    next(iter(on))
                groups.setdefault('on %s, %s' % (preset, on[preset]), []).append(test)
        for preset, tests in elsewhere:
            groups['only %s has them: tools/check.py gate %s --presets %s --only tests' % (
                preset, component, preset)] = tests
        return sum(map(len, groups.values())), [
            '    %d not run (%s): %s' % (len(tests), why, ', '.join(sorted(tests)))
            for why, tests in groups.items()]

    def not_run(self):
        """The line that names the steps a stopped gate never reached, or None."""
        if self.stopped is None or not self.left:
            return None
        return 'NOT RUN: %s (%s)' % (', '.join(self.left), (
            'what a check of seconds finds ends a gate, with --keep-going too' if self.always else
            '--keep-going runs every step, whatever fails'))

    def only_skips(self):
        """What to say of a gate in which nothing else failed than tests that skipped."""
        known = {t: why for one, _ in self.skips for t, why in one.items()}
        others = {t: why for _, one in self.skips for t, why in one.items()}
        if not others:
            return 'FAILED only by skips known on this machine: %s; every other test passed' % (
                ', '.join('%s (%s)' % one for one in sorted(known.items())))
        return 'FAILED only by skips, and these are not known here: %s' % ', '.join(
            '%s (%s)' % (t, why[0] if why else 'it does not say why')
            for t, why in sorted(others.items()))

    def summary(self, most=5):
        """The closing lines: each preset's build and test time, the slowest steps."""
        self.end()
        if self.watch:
            self.watch.stop()
        lines = ['time %s: build %s, tests %s' % (p, seconds(b), seconds(t))
                 for p, (b, t) in self.presets.items()]
        if len(self.took) > 1:
            slowest = sorted(self.took, key=lambda s: -s[1])[:most]
            lines.append('slowest steps: %s; %s in all' % (
                ', '.join('%s %s' % (step, seconds(secs)) for step, secs in slowest),
                seconds(self._now() - self._begun)))
        return lines
