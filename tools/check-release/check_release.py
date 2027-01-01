#!/usr/bin/env python3
"""Release-criteria check (plan/rules.md, "Library obligations"): fails every library or driver in
the build manifest that lacks one of the things a release needs.

    tools/check-release/check_release.py build/linux-gcc [--only NAME ...]

For each component of kind portable, driver, hosted or machine, and each directory under platforms/
(a QEMU test counts as a test, a bootable image as the example), it checks the list below; for a
header set (cmake/registry.json's header_sets: platforms/web-host), only the readme and footprint
items and the scans, since its target, tests and version are its covering component's:
  standalone   its CMakeLists.txt is a project of its own (tools/ci.sh standalone builds it)
  tests        a vtr_test
  benchmark    a vtr_benchmark (for a platform, also an image named *_bench timed in the guest)
  example      a vtr_example (a standalone use of the library)
  fuzz         a vtr_fuzz, when the README declares untrusted input
  readme       README.md with a "Status: <level> (<version>)" line (level experimental,
               preview or stable, decision 0003; version as in project()), sections for
               ownership, "Not supported" and "Verification", and the two declaration
               lines below
  changelog    CHANGELOG.md with a "## <version>" entry; for a preview or stable version
               from 0.4.0 on, the entry names every "Known hazards" title of the README
               (plan phase 7: no README lists a hazard the release notes do not); of any
               other, the whole file does, once it has a "- Known hazards:" item
  footprint    the footprint gate the README names is a registered test
and the README and convention scans of readme_checks.py (files, names-line, identifiers,
matrices, headings, test-files, config-valid, freestanding, case-counts). Without --only, it also
checks that each component the new-library skill names as an exemplar (.claude/skills/new-library/
exemplars.md) has no entry in ratchet.json (exemplars). A file is named in "## Files" by its path
from the component (`src/x.cpp`) or from include/ (`vtr/x/y.hpp`), in backticks.

A component that has a usage guide also keeps it current (usage): USAGE.md has the
template's shape, each of its code blocks is the text of its example, a test compares every
example's output (tools/usage/usage_guide.py), and a branch that changes a public header
changes the guide or an example too, or says why not in the CHANGELOG
(tools/usage/usage_current.py). Nothing of it goes into ratchet.json.

The scans' backlog is held by tools/check-release/ratchet.json: a finding listed there
is reported as held, not failed; a listed finding that is gone fails until its entry is
removed (the ratchet only shrinks); a check with an "until" date fails its listed
findings after that date. "known" lists names that rightly resolve nowhere (generated,
external, or named as absent), with the reason.

Test names are read without a configure (tools/cmake_tests.py) for each preset in
PRESETS, or from ctest where that preset is configured and the reader cannot follow its
CMake. A name found in no preset while a preset could not be read is reported as
unchecked, not as missing.

README declarations (one line each, anywhere in the file):
  Untrusted input: <what> | none
      Untrusted input needs a fuzz target: the library's own vtr_fuzz, or the targets the
      line names in backticks (`netstack_input_fuzz`), each a registered <name>_replay test.
  Footprint gate: `<ctest name>` [, `<ctest name>` ...]
      Only the backticked names are read; other text on the line is ignored. A component
      in hal/windows/ writes `none (why)`: its programs have no symbol table to check.
A gate may be registered in another preset (the image gates are kvm-x86_64 tests).
A run checks the build directory's components and those that another preset alone has
(hal/windows/ is in no Linux preset's manifest). A NAME of --only that no preset has fails.
Prints one line per component with what fails, the remedy of each failing scan, and one
line of counts; exit status 1 if anything fails.
"""
import argparse
import datetime
import json
import pathlib
import re
import sys
from concurrent.futures import ProcessPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools' / 'check-release'))
sys.path.insert(0, str(ROOT / 'tools' / 'usage'))
import cmake_tests  # noqa: E402
import readme_checks  # noqa: E402
import registry  # noqa: E402  cmake/registry.json's header sets
import usage_current  # noqa: E402
import usage_guide  # noqa: E402
from ci import run as ci_run  # noqa: E402  what the tiers run of a preset's tests

KINDS = ('portable', 'driver', 'hosted', 'machine', 'platform')
# The presets whose tests a README or a footprint gate may name; together they register
# every test (linux-clang an example's output that differs with the compiler, linux-fuzz the
# replay tests' fuzz-built twins, windows-clang the Windows backends', wasm the tests in a
# browser, the rest the image tests).
PRESETS = ('linux-gcc', 'linux-clang', 'linux-fuzz', 'windows-clang', 'wasm', 'kvm-x86_64',
           'qemu-aarch64', 'qemu-aarch64-kernel', 'qemu-cortex-m', 'qemu-riscv32')
RATCHET = ROOT / 'tools' / 'check-release' / 'ratchet.json'
EXEMPLARS = ROOT / '.claude' / 'skills' / 'new-library' / 'exemplars.md'


class Presets:
    """What the presets' CMake files say, all presets together: `tests`, every test name; `unread`,
    {preset: why its names could not be read}; `examples`, the tests that compare an example's
    output (usage_guide.tested_examples) and those that a tier runs (usage_guide.tier_tests), and
    `examples_whole`, whether every preset's are in it; `components`, {name: manifest entry};
    `sources`, {test: its executable's sources} of the presets SOURCED, for case-counts."""

    def __init__(self):
        self.tests, self.unread, self.examples, self.components = set(), {}, [], {}
        self.examples_whole, self.sources = True, {}


# The two presets that together register every test program; of a test that both have, the first
# one's sources count. One whose CMake files cannot be read without a configure has none (its
# counts are not checked).
SOURCED = ('linux-gcc', 'windows-clang')


def _preset_tests(preset):
    """(preset, its test names or None, why there are none, its tested examples or None,
    its components, its tests' sources)."""
    try:
        it = cmake_tests.interpret(preset)
        tier = usage_guide.tier_tests(it, dict(ci_run.PRESETS).get(preset))
        sources = cmake_tests.sources_of(it)
        return (preset, it.tests, None, usage_guide.tested_examples(it) + tier,
                cmake_tests.manifest_of(it), {k: v for k, v in sources.items() if v})
    except cmake_tests.Unsupported as e:
        names = cmake_tests.ctest_names(preset)
        return preset, names, None if names is not None else str(e), None, [], {}


def read_presets(presets=PRESETS):
    """Presets of the presets named."""
    out, sources = Presets(), {}
    with ProcessPoolExecutor(max_workers=min(len(presets), 4)) as pool:
        for preset, got, why, examples, comps, sources[preset] in pool.map(
                _preset_tests, presets):
            if got is None:
                out.unread[preset] = why
            else:
                out.tests.update(got)
            if examples is None:
                out.examples_whole = False
            else:
                out.examples += examples
            for c in comps:
                out.components.setdefault(c['name'], c)
    for preset in reversed(SOURCED):
        out.sources.update(sources.get(preset, {}))
    return out


def usage_findings(comp, presets, branch):
    """What is not current in a component's usage guide (USAGE.md; none, no finding): its
    shape, each code block that is not its example, each example no test holds to its output,
    a grade resting on code no example has, and a public header the branch (usage_current.py)
    changed without a look at the guide."""
    d = pathlib.Path(comp['dir'])
    out = branch.problems(str(d.resolve().relative_to(branch.root.resolve()))) \
        if branch.base else []
    if (d / 'USAGE.md').is_file():
        text = (d / 'USAGE.md').read_text(encoding='utf-8')
        out += usage_guide.shape_problems(comp['name'], text)
        out += usage_guide.block_problems(d, text)
        if presets.examples_whole:
            out += usage_guide.example_problems(d, presets.examples, text)
        out += usage_guide.grade_problems(d, text) + usage_guide.note_problems(text)
    return ['usage: ' + f for f in out]


def hold(name, found, ratchet, today, skip=()):
    """Splits one component's scan findings against the ratchet:
    (failures as strings, number held). The checks in `skip` were not run."""
    fails, held = [], 0
    known = ratchet.get('known', {}).get(name, {})
    for check, item in found:
        entry = ratchet.get(check, {})
        listed = item in entry.get('held', {}).get(name, ())
        if check == 'identifiers' and item in known:
            continue
        until = entry.get('until')
        if listed and until and today > datetime.date.fromisoformat(until):
            fails.append('%s: %s (the ratchet ended %s)' % (check, item, until))
        elif listed:
            held += 1
        else:
            fails.append('%s: %s' % (check, item))
    have = set(found)
    for check, entry in ratchet.items():
        if check in ('_doc', 'known') or check in skip:
            continue
        for item in entry.get('held', {}).get(name, ()):
            if (check, item) not in have:
                fails.append('%s: "%s" is fixed; remove it from ratchet.json' % (check, item))
    for item in () if 'identifiers' in skip else known:
        if ('identifiers', item) not in have:
            fails.append('identifiers: "%s" now resolves; remove it from known' % item)
    return fails, held


# The README sections every component and header set has: (title, heading pattern).
SECTIONS = (('ownership', r'^## .*[Oo]wnership'), ('Not supported', r'^## Not supported'),
            ('Verification', r'^## Verification'))


def check_header_set(comp, tests):
    """A header set's release fields (it has no CMakeLists.txt, version, target or tests of
    its own: the component that covers it has those): its README with the ownership, "Not
    supported" and "Verification" sections and the two declaration lines."""
    readme = pathlib.Path(comp['dir']) / 'README.md'
    if not readme.exists():
        return ['README.md']
    text, missing = readme.read_text(), []
    for title, pat in SECTIONS:
        if not re.search(pat, text, re.M):
            missing.append('README section ' + title)
    if not re.search(r'^Untrusted input: (.+)$', text, re.M):
        missing.append('README "Untrusted input:" line')
    g = re.search(r'^Footprint gate: (.+)$', text, re.M)
    if not g:
        missing.append('README "Footprint gate:" line')
    else:
        for name in re.findall(r'`([\w-]+)`', g.group(1)) or ['']:
            if name not in tests:
                missing.append('footprint gate %s (not a registered test)' % (name or
                                                                              '(none named)'))
    return missing


LISTS_HAZARDS = re.compile(r'^\s*- Known hazards?\b[^\n:]*:', re.M | re.I)


def unnamed_hazards(readme, notes):
    """The titles of the README's "Known hazards" that NOTES, a text of its CHANGELOG, has not.
    Neither the case nor where a line breaks counts, nor code quotes or the mark at the end."""
    def words(text):
        return ' '.join(text.replace('`', '').split())
    hazards = re.search(r'^## Known hazards\n(.*?)(?=^## |\Z)', readme, re.M | re.S)
    titles = re.findall(r'^- \*\*(.+?)\*\*', hazards.group(1) if hazards else '', re.M | re.S)
    named = words(notes).lower()
    return [title for title in (words(t).rstrip('.:,;') for t in titles)
            if title.lower() not in named]


def check(comp, tests):
    if comp['kind'] == 'header-set':
        return check_header_set(comp, tests)
    d = pathlib.Path(comp['dir'])
    cm = (d / 'CMakeLists.txt').read_text()
    missing = []
    if not re.search(r'^project\(', cm, re.M):
        missing.append('standalone (no project())')
    platform = comp['kind'] == 'platform'
    for fns, what in ((('vtr_test', 'vtr_qemu_test') if platform else ('vtr_test',), 'tests'),
                      (('vtr_benchmark',), 'benchmark'),
                      (('vtr_example', 'vtr_uefi_image', 'vtr_mcu_image', 'vtr_kernel_image')
                       if platform else ('vtr_example',), 'example')):
        if not any(fn + '(' in cm for fn in fns):
            # A platform's benchmark may be an image timed in the guest (runtime_bench).
            if not (platform and what == 'benchmark' and
                    re.search(r'vtr_(uefi|mcu|kernel)_image\(NAME \w+_bench\b', cm)):
                missing.append(what)
    readme = d / 'README.md'
    if not readme.exists():
        return missing + ['README.md']
    text = readme.read_text()
    version = re.search(r'^project\([\w-]+ VERSION (\d+\.\d+\.\d+)', cm, re.M)
    st = re.search(r'^Status: (experimental|preview|stable) \((\d+\.\d+\.\d+)\)', text, re.M)
    if not st:
        missing.append('README "Status: <experimental|preview|stable> (<version>)" line')
    elif version and st.group(2) != version.group(1):
        missing.append('README status version %s != project() %s' % (st.group(2), version.group(1)))
    elif st.group(1) == 'stable' and st.group(2).startswith('0.'):
        missing.append('stable needs a 1.x version (decision 0003)')
    changelog = d / 'CHANGELOG.md'
    if version and (not changelog.exists() or not re.search(
            r'^## ' + re.escape(version.group(1)) + r'\b', changelog.read_text(), re.M)):
        missing.append('CHANGELOG.md entry for ' + version.group(1))
    elif version and st and st.group(1) != 'experimental' and \
            tuple(int(x) for x in version.group(1).split('.')) >= (0, 4, 0):
        # Phase 7: a released version's notes name every hazard its README lists.
        log = changelog.read_text()
        entry = log.split('## ' + version.group(1), 1)[1].split('\n## ', 1)[0]
        # A hazard found after the release is named in the next release's notes.
        if '## Unreleased' in log:
            entry += log.split('## Unreleased', 1)[1].split('\n## ', 1)[0]
        missing += ['release notes for %s do not name the hazard "%s"' % (version.group(1), title)
                    for title in unnamed_hazards(text, entry)]
    elif version and LISTS_HAZARDS.search(changelog.read_text()):
        missing += ['CHANGELOG.md lists hazards, and not the README\'s "%s"' % title
                    for title in unnamed_hazards(text, changelog.read_text())]
    for title, pat in SECTIONS:
        if not re.search(pat, text, re.M):
            missing.append('README section ' + title)
    m = re.search(r'^Untrusted input: (.+)$', text, re.M)
    if not m:
        missing.append('README "Untrusted input:" line')
    elif not re.match(r'none\b', m.group(1).strip().lower()):  # 'none (reason)' allowed
        named = re.findall(r'`(\w+_fuzz)`', m.group(1))
        for t in named:  # a target elsewhere (the stack's input target covers ARP, IPv4, UDP)
            if t + '_replay' not in tests:
                missing.append('fuzz target %s (no %s_replay test)' % (t, t))
        if not named and 'vtr_fuzz(' not in cm:
            missing.append('fuzz target (README declares untrusted input)')
    g = re.search(r'^Footprint gate: (.+)$', text, re.M)
    if not g:
        missing.append('README "Footprint gate:" line')
    else:
        # The field's value is its backticked test names; any prose around them (a
        # parenthetical) is ignored, so it cannot break the parse (review C-G11).
        names = re.findall(r'`([\w-]+)`', g.group(1))
        windows = d.parts[-3:-1] == ('hal', 'windows')
        if not names and not (windows and g.group(1).startswith('none (')):
            missing.append('README "Footprint gate:" names no test in backticks')
        for name in names:
            if name not in tests:
                missing.append('footprint gate %s (not a registered test)' % name)
    return missing


def exemplar_findings(text, comps, ratchet):
    """The `exemplars` check: each component the new-library skill names as an exemplar
    (the backticked libraries/, hal/ and platforms/ paths in the Exemplar column of
    exemplars.md's table) passes every scan, so no ratchet entry holds a finding of it. A
    worker copies an exemplar's broken parts along with the good ones. Returns failures."""
    dirs = sorted(((pathlib.Path(c['dir']).resolve(), c['name']) for c in comps),
                  key=lambda x: -len(x[0].parts))
    out, named = [], []
    for row in re.findall(r'^\|[^|\n]*\|([^|\n]*)\|', text, re.M):
        for tok in re.findall(r'`((?:libraries|hal|platforms)/[^`]+)`', row):
            p = (ROOT / tok).resolve()
            hit = next((n for d, n in dirs if p == d or d in p.parents), None)
            if hit is None:
                out.append('%s names no component' % tok)
            elif hit not in named:
                named.append(hit)
    if not named and not out:
        out.append('no exemplar found in the table')
    for name in named:
        for check, entry in ratchet.items():
            if check in ('_doc', 'known'):
                continue
            items = entry.get('held', {}).get(name, ())
            if items:
                out.append('%s holds %d %s finding(s) in ratchet.json (%s)' %
                           (name, len(items), check, '; '.join(items)))
    return out


def components(manifest):
    """The manifest's components of KINDS and every platforms/ directory, once each."""
    # Platforms are libraries only in the freestanding build; check their directories
    # directly. Their example is a bootable image and their tests may run under QEMU.
    out = {}
    for comp in sorted(manifest, key=lambda c: c['name']):
        if comp['kind'] in KINDS:
            out.setdefault(str(pathlib.Path(comp['dir']).resolve()), comp)
    for d in sorted((ROOT / 'platforms').iterdir()):
        if (d / 'CMakeLists.txt').exists():
            out.setdefault(str(d.resolve()), {'name': d.name, 'dir': str(d), 'kind': 'platform'})
    # Header sets (cmake/registry.json): headers with no target, checked by their README.
    for name in registry.header_sets():
        d = ROOT / registry.header_set(name)[0]
        out.setdefault(str(d.resolve()), {'name': name, 'dir': str(d), 'kind': 'header-set'})
    return list(out.values())


def chosen(manifest, everywhere, only):
    """(the components to check, all that their matrices' scopes are read from, what to say of
    those left out, the names of `only` that nothing has). `manifest` is the build
    directory's; `everywhere`, {name: entry} of every preset, adds to it (a Windows backend is
    in no Linux preset's manifest)."""
    known = {c['name'] for c in manifest}
    more = [c for n, c in sorted(everywhere.items()) if n not in known]
    comps = components(manifest + more)
    if not only:
        return comps, comps, [], []
    names = {c['name'] for c in comps}
    kinds = {c['name']: c['kind'] for c in manifest + more}
    notes = ['[skip] release %s: a component of kind %s has no release check' % (n, kinds[n])
             for n in only if n in kinds and n not in names]
    return ([c for c in comps if c['name'] in only], comps, notes,
            [n for n in only if n not in names and n not in kinds])


def with_public_headers(files, component_of):
    """The names of the components that have one of `files` as a public header. An application has
    no release check (gate.component_steps)."""
    found = {component_of(f) for f in files if '/include/' in f and f.endswith(('.hpp', '.h'))
             and f.startswith(('libraries/', 'hal/', 'platforms/'))}
    return sorted(name for name, _ in found - {None})


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('build', help='a configured build directory (for its manifest)')
    ap.add_argument('--only', nargs='*', default=None)
    ap.add_argument('--of', nargs='+', metavar='FILE', help='only the components that have one of '
                    'the FILEs as a public header (commit_checks.py)')
    ap.add_argument('--guides', action='store_true', help='also what `tools/usage/usage.py '
                    'check` does, of every guide: with one reading of the presets for both')
    ap.add_argument('-v', '--verbose', action='store_true', help='also list passing components')
    a = ap.parse_args()
    if a.of:
        import gate  # it is not needed otherwise
        a.only = with_public_headers(a.of, lambda f: gate.component_of(f, str(ROOT)))
        if not a.only:
            print('check_release: no component has one of these files as a public header')
            return
        if not (pathlib.Path(a.build) / 'vtr-manifest.json').is_file():
            print('[note] not checked, since %s is not configured: tools/check.py gate %s --only '
                  'release' % (a.build, ','.join(a.only)))
            return
    if not (pathlib.Path(a.build) / 'vtr-manifest.json').is_file():
        name = pathlib.PurePath(a.build).name
        ap.error('%s is no configured build directory. %s' % (a.build, (
            'For the component: tools/check.py precheck %s' % name if a.build in (name, name + '/')
            else 'It is build/PRESET, after cmake --preset PRESET')))
    manifest = json.loads((pathlib.Path(a.build) / 'vtr-manifest.json').read_text())
    ratchet = json.loads(RATCHET.read_text())
    presets = read_presets()
    tests, unread = presets.tests, presets.unread
    branch = usage_current.Branch(ROOT)
    comps, scoped, notes, unknown = chosen(manifest, presets.components, a.only)
    tree = readme_checks.Tree(tests, cmake_tests_presets(), presets.sources)
    scopes = readme_checks.matrix_scopes(scoped)
    today = datetime.date.today()
    bad = held = unchecked = 0
    failed_checks = set()
    for name in unknown:
        bad += 1
        print('[FAIL] %-18s no preset has a component of this name' % name)
    for comp in comps:
        missing = check(comp, tests)
        if unread:  # a name only an unread preset could register is not known to be missing
            gone = [m for m in missing if 'not a registered test' in m or '_replay test' in m]
            unchecked += len(gone)
            missing = [m for m in missing if m not in gone]
        found = readme_checks.findings(comp, tree, scopes)
        skip = ('identifiers',) if unread else ()  # a test name may be in the unread preset
        found = [f for f in found if f[0] not in skip]
        fails, n = hold(comp['name'], found, ratchet, today, skip)
        held += n
        failed_checks.update(f.split(':')[0] for f in fails)
        missing += fails + usage_findings(comp, presets, branch)
        if missing:
            bad += 1
            print('[FAIL] %-18s %s' % (comp['name'], '; '.join(missing)))
        elif a.verbose:
            print('[ok]   %s' % comp['name'])
    if not a.only:
        for f in exemplar_findings(EXEMPLARS.read_text(), comps, ratchet):
            bad += 1
            print('[FAIL] exemplars          %s' % f)
    for check_name in sorted(failed_checks & set(readme_checks.REMEDY)):
        print('  fix %s: %s' % (check_name, readme_checks.REMEDY[check_name]))
    for preset, why in sorted(unread.items()):
        print('[unchecked] %s: its tests could not be read (%s); configure it' % (preset, why))
    if branch.base is None:
        print('[unchecked] usage: no main to compare the public headers with')
    if not presets.examples_whole:
        print('[unchecked] usage: which examples have their output checked')
    for note in notes:
        print(note)
    print('check_release: %d checked, %d failed, %d findings held by '
          'ratchet.json%s' % (len(comps), bad, held,
                              ', %d test names unchecked' % unchecked if unread else ''))
    guides = 0
    if a.guides:
        import usage  # it imports this file
        guides = usage.check(presets)
    sys.exit(1 if bad or guides else 0)


def cmake_tests_presets():
    with open(ROOT / 'CMakePresets.json') as f:
        return {p['name'] for p in json.load(f)['configurePresets']}


if __name__ == '__main__':
    main()
