"""Mutation specs: checking them without a build, selecting entries (`--since`,
`--only`, `--match`), appending an entry, and merging specs (`--union`)."""
import collections
import concurrent.futures
import functools
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import cmake_tests  # noqa: E402  test names and sources without a configure

from . import spec_text  # noqa: E402
from . import warn  # noqa: E402


# Said wherever entries are shown as `#N` (a `[STALE]` line, a run, `--list`): an index is
# 0-based, and a reader counting from 1 rewrote the wrong entry (12d json review
# self-review).
NUMBERING = ('mutate: #N is an entry\'s 0-based index in its spec (the first entry is #0), '
             'as --only takes it')

# The preset of a "test" entry that names none, and of a run without -p.
DEFAULT_PRESET = 'linux-gcc'

# A why that records a survivor: "Survives: ...", "(survives: ...)", "SURVIVES on ...",
# "expected survivor": at the start, or after punctuation. A why describing the tool's own
# handling of survivors ("an expected survivor fails the run") has no such punctuation.
SAYS_SURVIVES = re.compile(r'(?:^|[(:.;,]\s*)(?:expected survivor|surviv(?:es|ing)\b)', re.I)


def patch_cases(text):
    """The TEST_CASE names a unified diff adds (its '+' lines)."""
    added = '\n'.join(line[1:] for line in text.splitlines()
                      if line.startswith('+') and not line.startswith('+++'))
    return [c for _, c in cmake_tests.case_names(added)]


def review_patch(spec, m, root, with_patch=None):
    """(the patch path, relative to `root`, whose added cases an entry's filter may name, or
    None; a problem or None). `with_patch` (--with-patch) applies to every entry; an entry's
    `"needs_patch": true` names the patch beside its review spec (`X-mutations.json`'s
    `X.patch`), a string names one by path."""
    need = m.get('needs_patch')
    if with_patch:
        return with_patch, None
    if need is None or need is False:
        return None, None
    if need is True:
        name = os.path.basename(spec)
        if not name.endswith('-mutations.json'):
            return None, '"needs_patch": true, but the spec is not a review\'s X-mutations.json'
        return os.path.join(os.path.dirname(spec), name[:-len('-mutations.json')] + '.patch'), None
    if isinstance(need, str):
        return need, None
    return None, '"needs_patch" is %r: true or a path' % (need,)


class Problem(str):
    """A line of spec_problems, with the entry that it is about."""
    entry = None


def whole(entry):
    """The lines that tell an entry, but for its file and its why, which the line of its problem
    has: each as the spec holds it, so that it can be copied from here into an edit."""
    return ['    "%s": %s' % (k, json.dumps(v, ensure_ascii=False)) for k, v in entry.items()
            if k not in ('file', 'why')] if isinstance(entry, dict) else []


# The entries that a check tells whole; a directory that moved makes hundreds stale.
TOLD_WHOLE = 20


def problem_lines(problems):
    """What a check prints of `problems`: each, and below an entry's last one the entry."""
    out, told, left = [], 0, 0
    for i, p in enumerate(problems):
        out.append(p)
        entry = getattr(p, 'entry', None)
        if entry is None or (i + 1 < len(problems) and
                             getattr(problems[i + 1], 'entry', None) is entry):
            continue
        told += 1
        if told <= TOLD_WHOLE:
            out += whole(entry)
        else:
            left += 1
    if left:
        out.append('mutate: %d entries with a problem are told by their first line alone, after '
                   '%d told whole: name one spec, or repair these first' % (left, TOLD_WHOLE))
    return out


def spec_problems(spec, entries, root, tests=None, stats=None, with_patch=None):
    """One line (a Problem) per problem in `entries` (a spec's parsed list), without building.
    `tests(preset)` gives {ctest name: sources or None} for a preset (None: unreadable,
    the test and filter go unchecked); without it they are not checked. `stats` (a
    collections.Counter), when given, counts the entries per oracle ('oracle cmd',
    'oracle PRESET') and the tests and filters checked or not ('test checked', 'test
    unchecked', 'filter checked', 'filter skipped'). A filter may also name a case that
    the entry's review patch adds (`review_patch`; `with_patch` for every entry)."""
    stats = stats if stats is not None else collections.Counter()
    if not isinstance(entries, list):
        return ['[STALE] %s: not a JSON list' % spec]
    out = []
    patches = {}
    for i, m in enumerate(entries):
        where = '%s#%d' % (spec, i)

        def bad(problem):
            why = m.get('why') if isinstance(m, dict) else None
            out.append(Problem('[STALE] %s (%s): %s%s' % (
                where, m.get('file') if isinstance(m, dict) else '?', problem,
                '; its why: %s' % why if why else '')))
            out[-1].entry = m
        if not isinstance(m, dict):
            bad('not an object')
            continue
        missing = [k for k in ('file', 'from', 'to') if not isinstance(m.get(k), str)]
        if missing:
            bad('no %s' % ', '.join('"%s"' % k for k in missing))
            continue
        if not m.get('test') and not m.get('cmd'):
            bad('neither "test" nor "cmd"')
        if 'expect' in m and m['expect'] != 'survives':
            bad('"expect" is %r; the only value is "survives"' % (m['expect'],))
        elif 'expect' not in m and SAYS_SURVIVES.search(str(m.get('why', ''))):
            bad('its "why" says it survives, but it has no "expect": "survives" (add it, '
                'or reword the why if a test kills it)')
        if m['from'] == m['to']:
            bad('"from" and "to" are the same')
        if m.get('cmd'):
            stats['oracle cmd'] += 1
        elif m.get('test'):
            stats['oracle ' + (m.get('preset') or 'linux-gcc')] += 1
        patch, problem = review_patch(spec, m, root, with_patch)
        if problem:
            bad(problem)
        extra = unwritten = None
        if patch:
            if patch not in patches:
                try:
                    patches[patch] = patch_cases(read_text(os.path.join(root, patch)))
                except FileNotFoundError:
                    # An entry's own patch: a review still writing its repro, whose cases
                    # are in the working tree; the entry is checked (and runs) against that.
                    # --with-patch names a file that must be there.
                    patches[patch] = None if with_patch else 'unwritten'
                except (OSError, UnicodeDecodeError):
                    patches[patch] = None
            extra = patches[patch]
            if extra == 'unwritten':
                extra, unwritten = None, patch
            elif extra is None:
                bad('its review patch %s cannot be read' % patch)
                extra = []
        if m.get('test') and not m.get('cmd') and tests:
            for why in test_problems(m, tests, root, stats, extra, unwritten):
                bad(why)
        elif m.get('test') and not m.get('cmd'):
            stats['test unchecked'] += 1
            stats['filter skipped'] += bool(m.get('filter'))
        try:
            text = read_text(os.path.join(root, m['file']))
        except (OSError, UnicodeDecodeError) as e:
            bad('cannot read the file: %s' % e.__class__.__name__)
            continue
        n = text.count(m['from'])
        if n != 1:
            moved = moved_to(m['file'], m['from'], root) if n == 0 else []
            bad('"from" occurs %d times (must be once): %r%s'
                % (n, m['from'][:60], '; it is in %s (moved: point "file" there)'
                   % ', '.join(moved) if moved else ''))
    return out


# Directories a component search does not enter (build output, a VCS's own).
SKIP_DIRS = {'build', '.git', '__pycache__', 'node_modules'}


def component_dir(rel, root):
    """The directory (relative to `root`) of the component holding `rel`: the nearest one
    above it with a CMakeLists.txt, else `rel`'s own directory (a tool's package)."""
    d = os.path.dirname(rel)
    while d:
        if os.path.isfile(os.path.join(root, d, 'CMakeLists.txt')):
            return d
        d = os.path.dirname(d)
    return os.path.dirname(rel)


def moved_to(rel, text, root, limit=4):
    """The files of `rel`'s component, other than `rel`, that hold `text` (a split moved
    an entry's code there and left the entry pointing at the old file; 12g host review
    fixes self-review), sorted, at most `limit`; [] for text of less than 8 characters,
    which would be found by chance. A spec holds it as a quotation, so none is named."""
    if len(text.strip()) < 8:
        return []
    rel = os.path.normpath(rel)
    base = component_dir(rel, root)
    found = []
    for d, subdirs, files in os.walk(os.path.join(root, base)):
        subdirs[:] = sorted(s for s in subdirs if s not in SKIP_DIRS
                            and not s.startswith('.'))
        for f in sorted(files):
            path = os.path.join(d, f)
            other = os.path.relpath(path, root)
            if other == rel or f.endswith('mutations.json') or os.path.getsize(path) > 1 << 20:
                continue
            try:
                if text in read_text(path):
                    found.append(other)
            except (OSError, UnicodeDecodeError):
                continue
            if len(found) == limit:
                return found
    return found


def test_problems(m, tests, root, stats=None, patch_cases_=None, unwritten=None):
    """The problems of an entry's "test" and "filter" against the preset's ctest names;
    `stats` counts as spec_problems says. `patch_cases_` are case names a review's patch
    adds, which the filter may name too. `unwritten` names the entry's review patch when
    it does not exist yet: the filter must then name a case of the working tree."""
    stats = stats if stats is not None else collections.Counter()
    preset = m.get('preset') or 'linux-gcc'
    known = tests(preset)
    flt = m.get('filter')
    if known is None:
        stats['test unchecked'] += 1
        stats['filter skipped'] += bool(flt)
        return []
    stats['test checked'] += 1
    names = [n for n in m['test'].split(',') if n]
    unknown = getattr(tests, 'unknown', {}).get(preset, {})
    guessed = ' (tools/cmake_tests.py does not know %s, and took it for empty in %s: the test ' \
              'may be registered all the same)' % (
                  ', '.join(unknown), '; '.join(unknown.values())) if unknown else ''
    out = ['"test" %r is not a ctest name in %s%s' % (n, preset, guessed) for n in names
           if n not in known]
    if not flt or out:
        stats['filter skipped'] += bool(flt)
        return out
    if len(names) != 1:
        stats['filter checked'] += 1
        return ['a "filter" applies to one test, not %d' % len(names)]
    sources = known[names[0]]
    if sources is None:
        stats['filter checked'] += 1
        return ['a "filter" on %s, which is not a harness test binary' % names[0]]
    cases = []
    for f in sources:
        try:
            cases += [c for _, c in cmake_tests.case_names(read_text(os.path.join(root, f)))]
        except (OSError, UnicodeDecodeError):
            pass
    # No TEST_CASE found in the sources (a name built by a macro): nothing to check against.
    stats['filter checked' if cases else 'filter skipped'] += 1
    if cases and not any(flt in c for c in cases + list(patch_cases_ or ())):
        if unwritten:
            hint = ' (its review patch %s does not exist yet, so the case must be in the ' \
                   'working tree)' % unwritten
        elif patch_cases_ is not None:
            hint = ' (nor of its review patch)'
        else:
            hint = ' (a case only a review\'s patch adds: "needs_patch": true, or --with-patch)'
        out.append('"filter" %r is in no TEST_CASE name of %s%s' % (flt[:60], names[0], hint))
    return out


READERS = 4  # processes that read presets at once (the machine is shared)


def read_preset(root, preset):
    """(what it did not know, the tables that CtestTables keeps) of a preset, or (why it cannot be
    read, None)."""
    try:
        it = cmake_tests.interpret(preset, root)
        return it.unknown, (cmake_tests.sources_of(it), cmake_tests.dirs_of(it, root),
                            cmake_tests.wraps_of(it), it.wrapped, it.sources)
    except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError) as e:
        return str(e)[:120], None


class CtestTables:
    """tests(preset) for spec_problems: {ctest name: sources or None}, tools/cmake_tests.py's
    reading, once per preset; `.dirs(preset)` gives {ctest name: the directory whose CMake
    files add it} from the same reading, and `.wraps(preset)` {ctest name: whether it is a
    script run on a binary the preset builds}, `.targets(preset)` {ctest name: the targets
    whose files its command names} and `.target_sources(preset)` {executable: its sources}.
    Each is None when the preset cannot be read, which `unread` then names."""

    def __init__(self, root):
        self.root, self.cache, self.unread = root, {}, []
        self.unknown = {}  # preset: {variable that its reading did not know: the condition}

    def read(self, preset):
        if preset not in self.cache:
            self.keep(preset, *read_preset(self.root, preset))
        return self.cache[preset]

    def keep(self, preset, unknown, tables):
        if tables is None:
            print('mutate: the tests of %s cannot be read (tools/cmake_tests.py: %s)'
                  % (preset, unknown))
            self.unread.append(preset)
        else:
            self.unknown[preset] = unknown
        self.cache[preset] = tables or (None,) * 5

    def ahead(self, presets):
        """Reads those of `presets` that are not read yet, a process for each, READERS at a
        time: a preset takes 4 s, and the specs of the tree name 13."""
        presets = [p for p in dict.fromkeys(presets) if p not in self.cache]
        if len(presets) < 2:
            return
        with concurrent.futures.ProcessPoolExecutor(min(READERS, len(presets))) as pool:
            for p, got in zip(presets, pool.map(read_preset, [self.root] * len(presets), presets)):
                self.keep(p, *got)

    def ahead_of(self, lists):
        """`ahead` for the entries of these specs, each as its JSON was read."""
        self.ahead(m.get('preset') or DEFAULT_PRESET for entries in lists
                   if isinstance(entries, list) for m in entries
                   if isinstance(m, dict) and m.get('test') and not m.get('cmd'))

    def __call__(self, preset):
        return self.read(preset)[0]

    def dirs(self, preset):
        return self.read(preset)[1]

    def wraps(self, preset):
        return self.read(preset)[2]

    def targets(self, preset):
        return self.read(preset)[3]

    def target_sources(self, preset):
        return self.read(preset)[4]


def ctest_tables(root):
    """A CtestTables for `root`."""
    return CtestTables(root)


def read_text(path):
    with open(path, encoding='utf-8') as f:
        return f.read()


def entries_or_none(path):
    """A spec's JSON, None when it cannot be read: who needs it says so."""
    try:
        return json.loads(read_text(path))
    except (OSError, ValueError):
        return None


def preset_names(root):
    """The configure presets that a build can use; None in a tree that says nothing of them."""
    path = os.path.join(root, 'CMakePresets.json')
    if not os.path.isfile(path):
        return None
    presets = json.loads(read_text(path))['configurePresets']
    return [p['name'] for p in presets if not p.get('hidden') and p['name'] != 'base']


def tracked_specs(root):
    """Every tracked `*mutations.json` outside plan/."""
    p = subprocess.run(['git', 'ls-files', '*mutations.json'], cwd=root,
                       capture_output=True, text=True, check=True)
    return [f for f in p.stdout.split() if not f.startswith('plan/')]


class Lost:
    """The names of tests and cases that the change of `files` since the commit `base` took
    out: `took(entry)` says whether it may have taken one that the entry names. A name that a
    file builds from parts is not seen, so a changed CMakeLists.txt counts for each spec in its
    directory (`near`)."""

    def __init__(self, files, root, base):
        self.went = ''  # the lines that the files held and hold no more
        self.near = tuple(f.removesuffix('CMakeLists.txt') for f in files
                          if f.endswith('/CMakeLists.txt'))
        for f in files:
            if f.endswith(('.md', 'mutations.json')):
                continue
            p = subprocess.run(['git', 'show', '%s:%s' % (base, f)], cwd=root,
                               capture_output=True, text=True, errors='replace')
            if p.returncode:
                continue  # a new file took nothing out
            try:
                with open(os.path.join(root, f), encoding='utf-8', errors='replace') as now:
                    new = self.joined(now.read())
            except OSError:
                new = ''
            kept = set(new.splitlines())
            self.went += ''.join(x + '\n' for x in self.joined(p.stdout).splitlines()
                                 if x not in kept)

    @staticmethod
    def joined(text):
        """`text` with its adjacent string literals as one: a TEST_CASE name on two lines."""
        return re.sub(r'"\s*"', '', text)

    def took(self, entry):
        # What a `cmd` names is not checked, so no change can make it stale.
        return any(n in self.went for n in (entry.get('test'), entry.get('filter'))
                   if isinstance(n, str) and n)


def touched_specs(files, root, base=None):
    """The tracked mutation specs that `files` (paths relative to `root`) concern: a spec
    among them, and one with an entry whose `file` is among them (its `from` may no longer
    be found there). With `base`, the commit they changed since, also one that names a test or
    a case that they may have renamed or removed (Lost). `check.py lint` and `--check-spec
    --changed` check these."""
    picked = set(files)
    lost = Lost(files, root, base) if base else None
    out = []
    for spec in tracked_specs(root):
        if spec in picked or lost and lost.near and spec.startswith(lost.near):
            out.append(spec)
            continue
        try:
            entries = json.loads(read_text(os.path.join(root, spec)))
        except (OSError, ValueError):
            out.append(spec)  # --check-spec reports what is wrong with it
            continue
        if isinstance(entries, list) and any(
                isinstance(e, dict) and (e.get('file') in picked or lost and lost.took(e))
                for e in entries):
            out.append(spec)
    return out


def check_specs(specs, root, tests=None, stats=False, numbering=True, with_patch=None):
    """Validates each spec; prints its problems and one summary line (with `stats`, two
    more: the entries per oracle, and the tests and filters checked). 0 if none. With
    `numbering`, a problem is followed by the NUMBERING note (a run that printed it
    already passes False). `with_patch`: as spec_problems takes it. The warnings (warn.py)
    are printed and counted too, and change no status."""
    problems, warned, count, counts = [], [], 0, collections.Counter()
    warnings, read = warn.Warnings(root), functools.cache(lambda f: text_or_none(root, f))
    parsed = []
    for spec in specs:
        try:
            parsed.append((spec, json.loads(read_text(os.path.join(root, spec)))))
        except (OSError, ValueError) as e:
            problems.append('[STALE] %s: cannot be read as JSON: %s' % (spec, e))
    if isinstance(tests, CtestTables):
        tests.ahead_of(entries for _, entries in parsed)
    for spec, entries in parsed:
        count += len(entries) if isinstance(entries, list) else 0
        problems += spec_problems(spec, entries, root, tests, counts, with_patch)
        if isinstance(entries, list):
            warned += ['[WARNING] %s#%d (%s): %s; its why: %s' % (
                spec, i, entries[i]['file'], text, entries[i].get('why'))
                       for i, text in warnings.of(spec, entries, read)]
    # A gate once passed on entries whose tests nobody had looked up.
    problems += ['[UNREAD] the tests of %s (above): what its entries name is not checked, so '
                 'this check fails' % p for p in getattr(tests, 'unread', ())]
    for p in problem_lines(problems) + warned:
        print(p)
    if (problems or warned) and numbering:
        print(NUMBERING)
    if stats:
        print(stats_lines(counts))
    print('mutate: check-spec: %d spec(s), %d entries, %d problem(s)%s'
          % (len(specs), count, len(problems),
             ', %d warning(s)' % len(warned) if warned else ''))
    return 1 if problems else 0


def text_or_none(root, path):
    try:
        return read_text(os.path.join(root, path))
    except (OSError, UnicodeDecodeError):
        return None


def stats_lines(counts):
    """--stats's two lines for spec_problems' counts."""
    oracles = sorted((k.split(' ', 1)[1], n) for k, n in counts.items()
                     if k.startswith('oracle '))
    return ('mutate: check-spec: entries per oracle: %s\n'
            'mutate: check-spec: tests %d checked, %d unchecked; filters %d checked, '
            '%d skipped' % (', '.join('%s %d' % o for o in oracles) or 'none',
                            counts['test checked'], counts['test unchecked'],
                            counts['filter checked'], counts['filter skipped']))


def entries_since(spec, entries, rev, root):
    """The entries of `spec` not in its copy at `rev` (every one if it had none)."""
    rel = os.path.relpath(os.path.abspath(spec), root)
    p = subprocess.run(['git', 'show', '%s:%s' % (rev, rel)], cwd=root, capture_output=True,
                       text=True)
    return new_entries(entries, p.stdout if p.returncode == 0 else None)


def new_entries(entries, old_text):
    """The entries not in `old_text` (a spec's earlier JSON, or None when it had none)."""
    try:
        old = json.loads(old_text) if old_text is not None else []
    except ValueError:
        old = []
    return [m for m in entries if m not in old]


def parse_only(text, count, new=None, branch=None):
    """The entry indices `--only` names among `count` entries: comma-separated N, A-B (both
    ends included), `new` (the indices in `new`, a set, given when the word is used) and
    `branch` (likewise, those in `branch`). ValueError naming the word it cannot read, or an
    index out of range."""
    out = set()
    for word in (w.strip() for w in text.split(',')):
        if not word:
            continue
        if word in ('new', 'branch'):
            given = new if word == 'new' else branch
            if given is None:
                raise ValueError('%s: no entries to compare with' % word)
            out |= set(given)
            continue
        m = re.fullmatch(r'(\d+)(?:-(\d+))?', word)
        if not m:
            raise ValueError('%r is not N, A-B, new or branch' % word)
        lo, hi = int(m.group(1)), int(m.group(2) or m.group(1))
        if lo > hi:
            raise ValueError('%r: a range runs low to high' % word)
        if hi >= count:
            raise ValueError('the spec has entries 0 to %d' % (count - 1))
        out |= set(range(lo, hi + 1))
    return out


def ranges(indices):
    """Sorted `indices` as `--only` takes them: '0-3,7'; 'none' when empty."""
    out, run = [], []
    for i in sorted(indices):
        if run and i == run[-1] + 1:
            run.append(i)
            continue
        if run:
            out.append('%d-%d' % (run[0], run[-1]) if len(run) > 1 else str(run[0]))
        run = [i]
    if run:
        out.append('%d-%d' % (run[0], run[-1]) if len(run) > 1 else str(run[0]))
    return ','.join(out) or 'none'


def select(entries, only=None, match=None, keep=None):
    """(index, entry) of the entries at the indices `only` (or all), that `match` (a
    compiled regex) finds in a field of, and that are in `keep` (or all)."""
    fields = ('file', 'why', 'test', 'filter', 'cmd', 'from')
    out = []
    for i, m in enumerate(entries):
        if only is not None and i not in only:
            continue
        if match and not any(match.search(str(m.get(k, ''))) for k in fields):
            continue
        if keep is not None and m not in keep:
            continue
        out.append((i, m))
    return out


def appended(text, entry):
    """`text` (a spec's JSON list) with `entry` as its last element on one line, the rest
    of the text untouched; None if the entry is already there."""
    if entry in json.loads(text):
        return None
    end = text.rindex(']')
    head = text[:end].rstrip()
    sep = '' if head.endswith('[') else ','
    return head + sep + '\n ' + json.dumps(entry, ensure_ascii=False) + '\n' + text[end:]


def append_entry(spec, entry):
    """Writes `entry` as the last element of the JSON list in `spec` (one line, the rest of
    the file untouched), or creates `spec` holding it. False if it is already there."""
    text = read_text(spec) if os.path.exists(spec) else '[\n]\n'
    new = appended(text, entry)
    if new is None:
        return False
    with open(spec, 'w', encoding='utf-8') as f:
        f.write(new)
    return True


def record(spec, entries, root, preset):
    """Appends each of `entries` that `spec` lacks, its file named from `root` and with the
    preset its test ran on (`preset` when the entry names none) unless that is the one an
    entry without the field runs on; how many were added. A command names its own preset."""
    added = 0
    for m in entries:
        m = dict(m, file=os.path.relpath(os.path.join(root, m['file']), root))
        if not m.get('cmd') and not m.get('preset') and preset != DEFAULT_PRESET:
            m['preset'] = preset
        added += append_entry(spec, m)
    return added


CONFLICT = re.compile(r'^(<{7}|\|{7}|={7}|>{7})(?: .*)?$')


def conflict_sides(text):
    """The whole texts of each side of a file holding git conflict markers (a diff3 base
    section dropped), or [text] when it holds none."""
    sides, state = ['', ''], None  # state: None common, 0 ours, 'base', 1 theirs
    found = False
    for line in text.splitlines(keepends=True):
        m = CONFLICT.match(line.rstrip('\n'))
        if m:
            found = True
            state = {'<': 0, '|': 'base', '=': 1, '>': None}[m.group(1)[0]]
            continue
        if state is None:
            sides = [s + line for s in sides]
        elif state != 'base':
            sides[state] += line
    return sides if found else [text]


def conflicted(specs):
    """Those of `specs` that hold a conflict: --union resolves the first one it is given, and the
    others are read as whole lists."""
    return [s for s in specs if len(conflict_sides(read_text(s))) > 1]


def merged_from(spec):
    """The entries of `spec` where the two sides of its conflict parted, as git holds them in
    its index; None when it holds none."""
    done = subprocess.run(['git', 'show', ':1:./' + os.path.basename(spec)], text=True,
                          cwd=os.path.dirname(os.path.abspath(spec)), capture_output=True,
                          check=False)
    return json.loads(done.stdout) if done.returncode == 0 else None


def without(text, entries):
    """`text` (a spec's JSON list) without `entries`, the rest of the text untouched."""
    for i in reversed([i for i, e in enumerate(json.loads(text)) if e in entries]):
        spans = spec_text.entry_spans(text)
        start, end = spans[i]
        if i + 1 < len(spans):
            end = spans[i + 1][0]
        elif i:  # the last one: with the comma before it
            start = spans[i - 1][1]
        text = text[:start] + text[end:]
    return text


def union(spec, others):
    """Merges into `spec` the entries of its conflict's later side and of `others` that its
    first side lacks. An entry that one side of the conflict deleted stays out. Returns (the
    number added, those left out, or None when git doesn't know where the sides parted)."""
    sides = conflict_sides(read_text(spec))
    lists = [json.loads(s) for s in sides]  # each side must parse
    base = merged_from(spec) if len(sides) > 1 else []
    gone = [e for e in base or () if any(e in s for s in lists) and
            not all(e in s for s in lists)]
    result, added = without(sides[0], gone), 0
    for e in [e for s in lists[1:] for e in s if e not in gone] + [
            e for o in others for e in json.loads(read_text(o))]:
        new = appended(result, e)
        if new is not None:
            result, added = new, added + 1
    with open(spec, 'w', encoding='utf-8') as f:
        f.write(result)
    return added, None if base is None else gone
