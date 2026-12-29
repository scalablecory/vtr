#!/usr/bin/env python3
"""Usage guides (plan/phase-12l-usage.md): where each component stands, their index, and the
guides' code blocks.

    tools/usage/usage.py status [--batch N] [NAME...]
    tools/usage/usage.py refresh NAME...    the examples' format, outputs and guide
    tools/usage/usage.py output TEST[,TEST...] [-p PRESET]    the .out files of these tests alone
    tools/usage/usage.py sync [NAME...]     each guide's code blocks from its examples;
                                            without a name the root README's too
    tools/usage/usage.py numbers [NAME...]  numbers in the guides that nothing holds
    tools/usage/usage.py index              writes libraries/USAGE.md's generated part
    tools/usage/usage.py check              in tools/ci.sh deps

`status` computes, for every component under libraries/ and hal/ that a preset builds, the
steps a component passes. Nothing is kept by hand:

  guide     USAGE.md exists, in the template's shape
            (.claude/skills/new-library/usage-template.md), or in its short form where phase
            12l gives the component that
  blocks    each of its code blocks is the text of the example its marker names, or what an
            image's test expects; each picture is an example's
  examples  every example is run by a test that compares its output (`vtr_example(...
            OUTPUT examples/x.out)`), whatever the guide shows, or is a BOARD's, compiled
  grade     "Where it stands" says shippable or informed demo, a demo with its frictions,
            each a line that an example has or a gap that the README states
  12m       an informed demo has an item in phase 12m that links its guide, with those
            frictions, why each other point of the rubric holds, and the target example; so
            has a component whose ratchet.json holds what only code can fix, which the guide
            lists too
  release   check_release.py finds nothing, and ratchet.json holds nothing of it that a
            README edit fixes
  readme    the README links USAGE.md above its first section

Each is `ok`, `-` (nothing there yet) or `FAIL` (there, and wrong); with a --batch or a NAME
the reasons follow. `batch` is the item of phase 12l that lists the component, `none` for one
that no item lists. `--batch 13` takes 13a and 13b too.

`refresh` is what to run after an example changed: it formats the examples, builds and runs them on
linux-gcc (those that only Clang's program prints on linux-clang, a Windows backend's on
windows-clang), writes the outputs (each `...` whose line, or whose lines around it, still match
stays; it names the others, to be put back by hand) and syncs. Read the outputs it names: from then
on they are the claim. `sync` rewrites the text of the blocks, never their markers or the prose
around them, but for the sentence above the list of frictions and the line that ends the first
section, a link to "In your own program". That is a part of the index file whose code blocks are
whole files, which `index` writes too. So are the root README's, but for its `sh` blocks: commands,
which no file holds. `check` fails when the index is stale, a guide's block is not its example's
text or the README's not its file's, one of those two lines is missing, a guide has not the shape
that check_release.py asks for or a grade that its examples and README bear out, a guide is of no
component that a preset builds, a command of the root README names a script, host, test or component
that is not there, or an open phase 12l lists what is no component or one twice. It ends with how
many guides it read.

`output` is for one or a few `*_runs` tests, and for those of no component (`examples/website`): it
writes the file that each compares with, in the way of `refresh`, from a build of PRESET
(linux-gcc; linux-clang for a `.clang.out`). It formats and syncs nothing.

`numbers` lists each number with a unit in a guide's text that neither an example's output
nor the README has. It is for a reader to look through: many are fair, as an input is.

Exit: 0 every step of every component shown is done (the others: nothing wrong), 1 not, 2 a
usage error."""
import argparse
import datetime
import functools
import json
import os
import pathlib
import re
import sys
import textwrap

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools' / 'check-release'))
sys.path.insert(0, str(ROOT / 'tools' / 'usage'))
import check_release  # noqa: E402
import cmake_tests  # noqa: E402
import generated_block  # noqa: E402
import once  # noqa: E402  an option given twice
import readme_checks  # noqa: E402
import usage_commands  # noqa: E402
import usage_guide as guide  # noqa: E402
import usage_numbers  # noqa: E402
import usage_plan as plan  # noqa: E402
import usage_refresh  # noqa: E402

STEPS = ('guide', 'blocks', 'examples', 'grade', '12m', 'release', 'readme')
MISSING, FAIL = '-', 'FAIL'
INDEX = 'libraries/USAGE.md'
README = 'README.md'
TOOL = 'tools/usage/usage.py'
WIDTH = 90


class Component:
    """One component: its name, directory from the root, batch, and {step: (`ok`, `-` or
    `FAIL`, [reason])}."""

    def __init__(self, name, directory, batch=None):
        self.name, self.dir, self.batch, self.steps = name, directory, batch, {}

    def done(self):
        return all(state == 'ok' for state, _ in self.steps.values())


def in_scope(entries, root):
    """{name: directory from the root} of the manifest entries under libraries/ and hal/."""
    out = {}
    for c in entries:
        d = pathlib.Path(c['dir'])
        rel = d.relative_to(root).as_posix() if d.is_absolute() else d.as_posix()
        if rel.startswith(('libraries/', 'hal/')):
            out[c['name']] = rel
    return out


def held(ratchet, name):
    """(what ratchet.json holds of a component that a README edit fixes, as `check: item`;
    what only code can fix, as items)."""
    readme, code = [], []
    for check, entry in ratchet.items():
        if check in ('_doc', 'known'):
            continue
        for item in entry.get('held', {}).get(name, ()):
            if check in readme_checks.CODE_ONLY:
                code.append(item)
            else:
                readme.append('%s: %s' % (check, item))
    return readme, code


class Release:
    """check_release.py's findings for one component at a time. The usage findings are not
    among them: they are steps of their own here."""

    def __init__(self, presets, ratchet):
        self.presets, self.ratchet = presets, ratchet
        self.tree = readme_checks.Tree(presets.tests, check_release.cmake_tests_presets(),
                                       presets.sources)
        entries = check_release.components(list(presets.components.values()))
        self.scopes = readme_checks.matrix_scopes(entries)

    def __call__(self, name):
        entry = self.presets.components[name]
        skip = ('identifiers',) if self.presets.unread else ()
        found = [f for f in readme_checks.findings(entry, self.tree, self.scopes)
                 if f[0] not in skip]
        fails, _ = check_release.hold(name, found, self.ratchet, datetime.date.today(), skip)
        return check_release.check(entry, self.presets.tests) + fails


def step(problems, there=True):
    """A step's state from what is wrong with it; `there` false: it was not begun."""
    return ('ok' if not problems else FAIL if there else MISSING, problems)


def readme_problems(d):
    f = d / 'README.md'
    opening = f.read_text(encoding='utf-8').split('\n## ', 1)[0] if f.is_file() else ''
    if re.search(r'\]\((?:\./)?USAGE\.md\)', opening):
        return []
    return ['README.md does not link USAGE.md above its first section']


def form_problems(name, text, short):
    """A short guide of a component that is not in `short`, phase 12l's list of them."""
    if guide.is_short(text) and name not in short:
        return ['it has the short form, which plan/%s does not give it' % plan.BATCHES]
    return []


def evaluate(comp, root, tested, release, ratchet, apis, short=()):
    """Fills comp.steps. `release` is a function from a name to check_release.py's failures,
    `apis` the text of phase 12m, `short` the components that may have the short form."""
    d = root / comp.dir
    there = (d / 'USAGE.md').is_file()
    text = (d / 'USAGE.md').read_text(encoding='utf-8') if there else ''
    none = ['no USAGE.md']
    s = comp.steps
    s['guide'] = step(guide.shape_problems(comp.name, text) +
                      guide.how_problems(text, index_from(d, root)) +
                      form_problems(comp.name, text, short) if there else none, there)
    s['blocks'] = step(guide.block_problems(d, text) if there else none, there)
    examples = guide.example_problems(d, tested, text)
    s['examples'] = step(examples, there or not (examples and
                                                 examples[0].startswith('no example')))
    s['grade'] = step(guide.grade_problems(d, text) + guide.note_problems(text)
                      if there else none, there)
    readme, code = held(ratchet, comp.name)
    if there:
        stands = guide.squeeze(dict(guide.sections(text)).get(guide.STANDS, ''))
        item = plan.api_items(apis, comp.dir)
        s['12m'] = step(plan.api_problems(item, text, code) +
                        ['"%s" does not list "%s" (held in ratchet.json)' % (guide.STANDS, h)
                         for h in code if guide.squeeze(h) not in stands])
    else:
        s['12m'] = step(none, False)
    s['release'] = step(release(comp.name) + ['ratchet.json holds ' + h for h in readme])
    links = readme_problems(d)
    s['readme'] = step(links + ([] if there else none), there or not links)


def load(root):
    """(the presets, {name: Component}, phase 12l's problems) of a tree, no step filled."""
    presets = check_release.read_presets()
    dirs = in_scope(presets.components.values(), root)
    text, _ = plan.read(root, plan.BATCHES)
    of, problems = plan.batches(text, dirs)
    return presets, {n: Component(n, d, of.get(n)) for n, d in dirs.items()}, problems


def table(comps, reasons):
    """The status lines of the components, in batch order, and the totals."""
    comps = sorted(comps, key=lambda c: (plan.batch_key(c.batch), c.dir))
    wide = max([len(c.name) for c in comps] + [9])
    out = ['batch %-*s %s' % (wide, 'component', ' '.join('%-8s' % s for s in STEPS))]
    for c in comps:
        states = [c.steps[s][0] for s in STEPS]
        out.append(('%-5s %-*s %s' % (c.batch or 'none', wide, c.name, ' '.join(
            '%-8s' % s for s in states))).rstrip())
        if reasons:
            seen = set()
            for s in STEPS:
                for why in c.steps[s][1]:
                    if why not in seen:
                        out.append('        %s: %s' % (s, why))
                    seen.add(why)
    out.append('usage: %d of %d components done; steps done: %s' % (
        sum(c.done() for c in comps), len(comps),
        ', '.join('%s %d' % (s, sum(c.steps[s][0] == 'ok' for c in comps)) for s in STEPS)))
    if not reasons and any(c.steps[s][0] == FAIL for c in comps for s in STEPS):
        out.append('usage: why a step is FAIL: tools/usage/usage.py status NAME')
    loose = [c.name for c in comps if c.batch is None]
    if loose:
        out.append('usage: %d in no batch of plan/%s: %s' % (
            len(loose), plan.BATCHES, ', '.join(loose)))
    return out


def cmd_status(root, batch, names, loaded=None, release=None, ratchet=None, out=print):
    presets, comps, problems = loaded or load(root)
    unknown = [n for n in names if n not in comps]
    if unknown:
        out('usage: no component under libraries/ or hal/: %s' % ', '.join(unknown))
        return 2
    shown = [c for c in comps.values() if (not names or c.name in names) and
             (batch is None or plan.in_batch(c.batch, batch))]
    if not shown:
        out('usage: batch %s lists no component%s' % (batch, ' of those' if names else ''))
        return 2
    if ratchet is None:
        ratchet = json.loads(check_release.RATCHET.read_text())
    release = release or Release(presets, ratchet)
    apis, _ = plan.read(root, plan.APIS)
    short, _ = plan.short_forms(plan.read(root, plan.BATCHES)[0], comps)
    for c in shown:
        evaluate(c, root, presets.examples, release, ratchet, apis, short)
    for line in table(shown, bool(batch or names)):
        out(line)
    for p in problems:
        out('usage: plan/%s: %s' % (plan.BATCHES, p))
    for preset, why in sorted(presets.unread.items()):
        out('[unchecked] %s: its tests could not be read (%s)' % (preset, why))
    if not presets.examples_whole:
        out('[unchecked] an example that only an unread preset runs is shown as not tested')
    return 0 if not problems and all(c.done() and c.batch for c in shown) else 1


def area(directory):
    parts = directory.split('/')
    return 'hal' if parts[0] == 'hal' else parts[1]


def index_body(root, dirs):
    """The generated part of the index: by area, each guide with its grade and what it is
    for, then the components that have none."""
    graded, without, areas = {}, {}, sorted({area(d) for d in dirs.values()} - {'hal'})
    counts = dict.fromkeys(guide.GRADES + (None,), 0)
    for name, d in sorted(dirs.items()):
        f = root / d / 'USAGE.md'
        if not f.is_file():
            without.setdefault(area(d), []).append(name)
            continue
        text = f.read_text(encoding='utf-8')
        grade = guide.grade_of(text)
        counts[grade] += 1
        path = '../' + d if d.startswith('hal/') else d.removeprefix('libraries/')
        graded.setdefault(area(d), []).append('- [%s](%s/USAGE.md): %s. **%s**' % (
            name, path, guide.tagline(text).rstrip('.'), grade or 'not graded'))
    total = sum(counts.values())
    out = ['%s of %d components %s a guide%s.' % (
        total or 'None', len(dirs), 'has' if total <= 1 else 'have',
        '' if total == len(dirs) else ' so far')]
    if total:
        out[0] += ' ' + ', '.join('%d %s' % (n, g or 'not graded')
                                  for g, n in counts.items() if n or g) + '.'
    for a in areas + ['hal']:
        if a in graded or a in without:
            out += ['', '### ' + a, '']
            out += graded.get(a, [])
            if a in without:
                out += [''] * (a in graded)
                out += textwrap.wrap('No guide yet: %s.' % ', '.join(without[a]), WIDTH,
                                     break_on_hyphens=False)
    return '\n'.join(out)


def with_index(root, dirs):
    """(the index's text, what it should be)"""
    f = root / INDEX
    text = f.read_text(encoding='utf-8')
    try:
        new = guide.with_files(f.parent, text)
    except ValueError as e:
        raise ValueError('%s: %s' % (INDEX, e)) from e
    return text, generated_block.splice(new, index_body(root, dirs), INDEX, TOOL, 'PLAN.md')


def with_readme(root):
    """(the root README's text, what it should be)"""
    text = (root / README).read_text(encoding='utf-8')
    try:
        return text, guide.with_files(root, text, but=('sh',))
    except ValueError as e:
        raise ValueError('%s: %s' % (README, e)) from e


def index_from(d, root):
    """The path of the index in a link of the guide in directory d."""
    return pathlib.PurePath(os.path.relpath(root / INDEX, d)).as_posix()


def cmd_index(root, dirs, out=print):
    text, new = with_index(root, dirs)
    if new != text:
        (root / INDEX).write_text(new, encoding='utf-8')
    out('usage: %s %s' % (INDEX, 'written' if new != text else 'is current'))
    return 0


def guides(root, dirs, names=()):
    """(name, its directory, its guide's text) of the components that have one."""
    for name, d in sorted(dirs.items()):
        if (not names or name in names) and (root / d / 'USAGE.md').is_file():
            yield name, root / d, (root / d / 'USAGE.md').read_text(encoding='utf-8')


def strays(root, dirs):
    """The guides, from the root, where a component would be and `dirs` has none."""
    found = (f.relative_to(root) for pattern in ('libraries/*/*', 'hal/*', 'hal/*/*')
             for f in root.glob(pattern + '/USAGE.md'))
    return sorted(f.as_posix() for f in found if f.parent.as_posix() not in dirs.values())


def cmd_sync(root, dirs, names, out=print):
    missing = [n for n in names if n not in {name for name, _, _ in guides(root, dirs)}]
    if missing:
        out('usage: no guide of %s' % ', '.join(missing))
        return 2
    status = 0
    for name, d, text in guides(root, dirs, names):
        try:
            new = guide.with_how(guide.with_note(guide.synced(d, text)), index_from(d, root))
        except ValueError as e:
            out('usage: %s: USAGE.md: %s' % (name, e))
            status = 1
            continue
        if new != text:
            (d / 'USAGE.md').write_text(new, encoding='utf-8')
            out('usage: %s: USAGE.md is written' % name)
    if not names:
        try:
            text, new = with_readme(root)
            if new != text:
                (root / README).write_text(new, encoding='utf-8')
                out('usage: %s is written' % README)
        except ValueError as e:
            out('usage: %s' % e)
            status = 1
    if not status:
        out('usage: sync: every block is its example\'s text')
    return status


def cmd_refresh(root, dirs, names, read, out=print, step=usage_refresh.refresh):
    """`read`: a function from a preset to its CMake interpreter."""
    unknown = [n for n in names if n not in dirs]
    if unknown:
        out('usage: no component under libraries/ or hal/: %s' % ', '.join(unknown))
        return 2
    status = 0
    for name in names:
        d = root / dirs[name]
        if not step(root, d, usage_refresh.programs(read, d / 'examples'), out):
            status = 1
        elif (d / 'USAGE.md').is_file():
            status = cmd_sync(root, dirs, (name,), out) or status
    return status


def cmd_numbers(root, dirs, names, out=print):
    """A list to look through, so its exit status says nothing of the guides."""
    unknown = [n for n in names if n not in dirs]
    if unknown:
        out('usage: no component under libraries/ or hal/: %s' % ', '.join(unknown))
        return 2
    total = 0
    for name, d, text in guides(root, dirs, names):
        found = usage_numbers.loose(d, text)
        total += len(found)
        for line, words in found:
            out('%s/USAGE.md:%d: %s' % (dirs[name], line, words))
    out('usage: %d numbers with a unit that no output and no README holds' % total)
    return 0


def cmd_check(root, dirs, out=print, names=((), ())):
    """`names`: those of the components and of the tests, for the root README's commands."""
    problems, numbers, read = [], 0, 0
    try:
        text, new = with_index(root, dirs)
        if text != new:
            problems.append('%s is stale: run `%s index`' % (INDEX, TOOL))
    except (OSError, ValueError) as e:
        problems.append(str(e))
    try:
        text, new = with_readme(root)
        if text != new:
            problems.append('%s: a code block is not its file: run `%s sync`' % (README, TOOL))
        problems += ['%s: %s' % (README, p) for p in usage_commands.problems(text, root, *names)]
    except (OSError, ValueError) as e:
        problems.append(str(e))
    for name, d, text in guides(root, dirs):
        problems += ['%s: USAGE.md: %s' % (name, p)
                     for p in guide.shape_problems(name, text) +
                     guide.block_problems(d, text) + guide.note_problems(text) +
                     guide.grade_problems(d, text) + guide.how_problems(text, index_from(d, root))]
        numbers += len(usage_numbers.loose(d, text))
        read += 1
    problems += ['%s: no preset builds a component there, so nothing reads it' % f
                 for f in strays(root, dirs)]
    text, is_open = plan.read(root, plan.BATCHES)
    if is_open:
        problems += ['plan/%s: %s' % (plan.BATCHES, p)
                     for p in plan.batches(text, dirs)[1] + plan.short_forms(text, dirs)[1]]
    for p in problems:
        out('usage: ' + p)
    if numbers:
        out('usage: for a reader, no failure: %d numbers that no output and no README holds '
            '(`%s numbers`)' % (numbers, TOOL))
    out('usage: check: %s' % ('%d problems' % len(problems) if problems else
                              'ok, %d guides' % read if read else
                              'no component has a guide, so it read none'))
    return 1 if problems else 0


def half_read(presets):
    """Whether a preset is missing from `presets` (check_release.Presets), and says so."""
    if not presets.unread and presets.examples_whole:
        return False
    print('usage: a preset\'s CMake files could not be read, so its components are '
          'unknown: %s' % (', '.join(sorted(presets.unread)) or 'see cmake_tests.py'))
    return True


def check(presets):
    """`usage.py check` with `presets` as they were read; `check_release.py --guides` asks this."""
    return 1 if half_read(presets) else cmd_check(
        ROOT, in_scope(presets.components.values(), ROOT),
        names=(presets.components, presets.tests))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    sp = sub.add_parser('status', help='each step of each component')
    sp.add_argument('--batch', metavar='N', help='only the components of batch N (1, 13a)')
    sp.add_argument('names', nargs='*', metavar='NAME')
    yp = sub.add_parser('sync', help="rewrite the guides' code blocks from the examples")
    yp.add_argument('names', nargs='*', metavar='NAME')
    rp = sub.add_parser('refresh', help='format, build and run the examples, write their '
                                        'outputs, sync')
    rp.add_argument('names', nargs='+', metavar='NAME')
    op = sub.add_parser('output', help='write the outputs that these tests compare with')
    op.add_argument('tests', metavar='TEST[,TEST...]')
    op.add_argument('-p', '--preset', default='linux-gcc')
    np = sub.add_parser('numbers', help='numbers in the guides that nothing holds')
    np.add_argument('names', nargs='*', metavar='NAME')
    sub.add_parser('index', help='write %s' % INDEX)
    sub.add_parser('check', help='a stale index or block, or a bad batch list, fails')
    a = once.refuse_two(ap).parse_args(argv)
    if a.cmd == 'status':
        return cmd_status(ROOT, a.batch, a.names)
    if a.cmd == 'output':
        return int(not usage_refresh.outputs(
            ROOT, a.preset, [n for n in a.tests.split(',') if n]))
    presets = check_release.read_presets()
    dirs = in_scope(presets.components.values(), ROOT)
    if a.cmd == 'sync':
        return cmd_sync(ROOT, dirs, a.names)
    if a.cmd == 'refresh':
        return cmd_refresh(ROOT, dirs, a.names, functools.lru_cache(cmake_tests.interpret))
    if a.cmd == 'numbers':
        return cmd_numbers(ROOT, dirs, a.names)
    if a.cmd == 'check':
        return check(presets)
    return 1 if half_read(presets) else cmd_index(ROOT, dirs)


if __name__ == '__main__':
    sys.exit(main())
