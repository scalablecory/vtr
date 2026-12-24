"""What the outer tier's `linux-gcc-dependents` stage (tools/ci/run.py) tests after the
changed components' own tests: the tests of their dependents, nearest first by the
dependency graph, as many as are predicted to fit in what the budget leaves.

  - A group is the tests of one owner: the deepest component whose directory holds the
    file that defined the test, else an application directory (the first two parts of
    that file's path: examples/hello-web, platforms/x86_64-uefi, tests/integration).
  - Components come by their distance from a changed one in the reverse dependency
    graph (the manifest's `deps`), then in manifest order (every dependency before its
    dependents). After a tree-wide change every component is a candidate, in manifest
    order. Applications come last, by name: after a tree-wide change all of them, else
    those whose build commands name a changed component or one of its dependents (a
    source, an include directory or a library under it).
  - A group costs its build steps ninja would run (tools/ci/cost.py prices them) and its
    tests' recorded seconds; a step two groups share is counted once. Groups are taken
    in order while the predicted time of all taken, times MARGIN plus ROUND per round,
    fits; one that does not fit is passed over, and a later smaller one may still fit.
    Every group passed over is listed in the verdict: the last line runs it.

The stage builds and tests what it took in one round, then predicts again from the tree
as that round left it, until nothing fits or nothing is left. Its build and tests are
stopped STOP seconds before the tier's deadline, so the run never ends over budget; a
group cut short there is listed as not reached, not as left."""
import collections
import os

MARGIN = 1.5  # predicted seconds are multiplied by this: a loaded machine runs slower
ROUND = 15  # seconds a round costs beyond its build and tests: configure, listing, ctest
STOP = 10  # the build and tests of a round end this long before the tier's deadline


def reverse_distances(manifest, changed):
    """{component name: its distance from the nearest of CHANGED (names)} over the
    reverse of MANIFEST's `deps` (0 for a changed one); components no changed one reaches
    are left out."""
    users = collections.defaultdict(list)
    for c in manifest:
        for d in c.get('deps', ()):
            users[d].append(c['name'])
    dist = {n: 0 for n in changed}
    frontier = sorted(changed)
    while frontier:
        nxt = []
        for n in frontier:
            for u in users.get(n, ()):
                if u not in dist:
                    dist[u] = dist[n] + 1
                    nxt.append(u)
        frontier = sorted(nxt)
    return dist


def owner(definer, component_dirs):
    """The group of a test defined in directory DEFINER (repository-relative): the
    deepest of COMPONENT_DIRS holding it, else its first two path parts."""
    best = max((c for c in component_dirs if definer == c or definer.startswith(c + '/')),
               key=len, default=None)
    return best if best else '/'.join(definer.split('/')[:2]) or '.'


def candidates(groups, manifest, root, changed, tree_wide, uses):
    """The groups (owner directories, keys of GROUPS) to consider, nearest first: those
    of the components a change reaches, excluding the changed ones themselves (their own
    tests are linux-gcc-changed's), then the applications; with TREE_WIDE every one.
    CHANGED: the changed components' names. USES(app, dirs): whether an application's
    build names one of DIRS (absolute)."""
    by_dir = {os.path.relpath(c['dir'], root): (i, c['name']) for i, c in enumerate(manifest)}
    dist = {} if tree_wide else reverse_distances(manifest, changed)
    comps, apps = [], []
    for g in groups:
        if g in by_dir:
            index, name = by_dir[g]
            if tree_wide:
                comps.append(((index,), g))
            elif dist.get(name, 0) > 0:
                comps.append(((dist[name], index), g))
        else:
            apps.append(g)
    reached = [os.path.join(root, d) for d, (_, n) in by_dir.items() if n in dist]
    apps = [a for a in sorted(apps) if tree_wide or uses(a, reached)]
    return [g for _, g in sorted(comps)] + apps


def predict(commands, tests, prices, jobs, margin=MARGIN):
    """Predicted wall seconds of building COMMANDS (a set) and running TESTS (seconds),
    without the round's fixed cost."""
    build = sum(prices[c] for c in commands) / jobs
    run = max(sum(tests) / jobs, max(tests, default=0))
    return margin * (build + run)


def choose(order, work, prices, available, jobs, margin=MARGIN, round_cost=ROUND):
    """(taken, passed over) of ORDER's groups: WORK[group] is (commands, test seconds),
    PRICES {command: seconds}; a group is taken when everything taken with it is
    predicted to fit in AVAILABLE seconds. A group with nothing to do is neither."""
    taken, over, commands, tests = [], [], set(), []
    for g in order:
        cmds, secs = work[g]
        if not cmds and not secs:
            continue
        if round_cost + predict(commands | set(cmds), tests + list(secs), prices, jobs,
                                margin) <= available:
            taken.append(g)
            commands |= set(cmds)
            tests += list(secs)
        else:
            over.append(g)
    return taken, over


def mentions(commands, dirs):
    """Whether a command of COMMANDS names a path under one of DIRS (absolute)."""
    marks = tuple(d.rstrip('/') + '/' for d in dirs)
    return any(m in c for c in commands for m in marks)
