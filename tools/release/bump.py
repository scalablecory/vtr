#!/usr/bin/env python3
"""Release bump across components (review C-G11): the version in project(), the README's
"Status: <level> (<version>)" line and the CHANGELOG entry, in one step.

    bump.py --version 0.5.0 --level preview --milestone M3 NAME...      bump these
    bump.py --version 0.5.0 --level preview --milestone M3 --from 0.4.0  every component now at 0.4.0
    bump.py ... --dry-run                                                 print what would change

For each component (its directory found by its CMakeLists.txt's vtr_library(NAME ...)):
- CMakeLists.txt: `project(<p> VERSION a.b.c` becomes the new version;
- README.md: the Status line becomes `Status: <level> (<version>).`, keeping what follows
  the version on that line;
- CHANGELOG.md: the `## Unreleased` heading becomes `## <version> (<date>, milestone <M>)`;
  with no Unreleased section, a new entry says nothing changed since the previous version.
A component already at the version is refused (bumping twice is a mistake to see). Nothing
is written if any component cannot be bumped. Decision 0003 has the levels.
"""
import argparse
import datetime
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
SEARCH = ('libraries', 'hal', 'platforms')
LEVELS = ('experimental', 'preview', 'stable')


def component_dirs(root=ROOT):
    """{name: directory} of every component with a vtr_library in its CMakeLists.txt."""
    out = {}
    for top in SEARCH:
        for cm in (root / top).rglob('CMakeLists.txt'):
            m = re.search(r'vtr_library\(NAME ([\w-]+)', cm.read_text())
            if m and m.group(1) not in out:
                out[m.group(1)] = cm.parent
    return out


def current_version(d):
    m = re.search(r'^project\([\w-]+ VERSION (\d+\.\d+\.\d+)', (d / 'CMakeLists.txt').read_text(),
                  re.M)
    return m.group(1) if m else None


def plan(name, d, version, level, milestone, date):
    """The new texts of the three files, or an error string."""
    old = current_version(d)
    if not old:
        return 'no project(... VERSION x.y.z) in its CMakeLists.txt'
    if old == version:
        return 'already at ' + version
    files = {}
    cm = (d / 'CMakeLists.txt').read_text()
    files['CMakeLists.txt'] = re.sub(r'^(project\([\w-]+ VERSION )\d+\.\d+\.\d+', r'\g<1>' + version,
                                     cm, count=1, flags=re.M)
    readme_p = d / 'README.md'
    if not readme_p.exists():
        return 'no README.md'
    readme = readme_p.read_text()
    new_readme, n = re.subn(r'^Status: (?:experimental|preview|stable) \(\d+\.\d+\.\d+\)',
                            'Status: %s (%s)' % (level, version), readme, count=1, flags=re.M)
    if n != 1:
        return 'README.md has no "Status: <level> (<version>)" line'
    files['README.md'] = new_readme
    log_p = d / 'CHANGELOG.md'
    if not log_p.exists():
        return 'no CHANGELOG.md'
    log = log_p.read_text()
    heading = '## %s (%s, milestone %s)' % (version, date, milestone)
    if re.search(r'^## Unreleased[ \t]*$', log, re.M):
        log = re.sub(r'^## Unreleased[ \t]*$', heading, log, count=1, flags=re.M)
    else:
        first = re.search(r'^## ', log, re.M)
        entry = '%s\n\n- No changes since %s; released with milestone %s.\n\n' % (heading, old,
                                                                                milestone)
        log = log[:first.start()] + entry + log[first.start():] if first else \
            log.rstrip('\n') + '\n\n' + entry
    files['CHANGELOG.md'] = log
    return files


def self_test():
    """Bumps a scratch tree: one component with an Unreleased entry, one without, one already
    at the version, one with no Status line; checks every file and the refusals."""
    import tempfile
    with tempfile.TemporaryDirectory() as t:
        root = pathlib.Path(t)

        def comp(name, version, status=True, unreleased=True):
            d = root / 'libraries' / 'core' / name
            d.mkdir(parents=True)
            (d / 'CMakeLists.txt').write_text(
                'project(vtr-%s VERSION %s LANGUAGES CXX)\nvtr_library(NAME %s KIND portable)\n'
                % (name, version, name))
            (d / 'README.md').write_text('# %s\n\n%s\n' % (
                name, 'Status: experimental (%s). Decision 0001.' % version if status else 'x'))
            (d / 'CHANGELOG.md').write_text('# Changelog: %s\n\nVersions...\n\n%s## %s\n\n- First.\n'
                                            % (name, '## Unreleased\n\n- Fixed a thing.\n\n'
                                               if unreleased else '', version))
            return d
        a = comp('a', '0.4.0')
        b = comp('b', '0.4.0', unreleased=False)
        comp('c', '0.5.0')
        comp('d', '0.4.0', status=False)
        dirs = component_dirs(root)
        checks = []
        pa = plan('a', dirs['a'], '0.5.0', 'preview', 'M3', '2026-12-10')
        checks.append(('a project', 'VERSION 0.5.0 LANGUAGES' in pa['CMakeLists.txt']))
        checks.append(('a status', 'Status: preview (0.5.0). Decision 0001.' in pa['README.md']))
        checks.append(('a changelog', '## 0.5.0 (2026-12-10, milestone M3)\n\n- Fixed a thing.'
                       in pa['CHANGELOG.md'] and '## Unreleased' not in pa['CHANGELOG.md']))
        pb = plan('b', dirs['b'], '0.5.0', 'preview', 'M3', '2026-12-10')
        checks.append(('b new entry', pb['CHANGELOG.md'].index('## 0.5.0') <
                       pb['CHANGELOG.md'].index('## 0.4.0') and
                       'No changes since 0.4.0' in pb['CHANGELOG.md']))
        checks.append(('c refused', plan('c', dirs['c'], '0.5.0', 'preview', 'M3', 'x') ==
                       'already at 0.5.0'))
        checks.append(('d refused', isinstance(plan('d', dirs['d'], '0.5.0', 'preview', 'M3', 'x'),
                                               str)))
        checks.append(('nothing written', 'VERSION 0.4.0' in (a / 'CMakeLists.txt').read_text()
                       and 'VERSION 0.4.0' in (b / 'CMakeLists.txt').read_text()))
    bad = [n for n, ok in checks if not ok]
    print('bump self-test: ' + ('ok' if not bad else 'FAILED: ' + ', '.join(bad)))
    return 1 if bad else 0


def main():
    if sys.argv[1:] == ['--self-test']:
        return self_test()
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('names', nargs='*')
    ap.add_argument('--version', required=True)
    ap.add_argument('--level', required=True, choices=LEVELS)
    ap.add_argument('--milestone', required=True)
    ap.add_argument('--date', default=datetime.date.today().isoformat())
    ap.add_argument('--from', dest='from_version', help='every component now at this version')
    ap.add_argument('--dry-run', action='store_true')
    a = ap.parse_args()
    if not re.fullmatch(r'\d+\.\d+\.\d+', a.version):
        print('bump: --version must be x.y.z')
        return 2
    if a.level == 'stable' and a.version.startswith('0.'):
        print('bump: stable needs a 1.x version (decision 0003)')
        return 2
    dirs = component_dirs()
    names = list(a.names)
    if a.from_version:
        names += sorted(n for n, d in dirs.items() if current_version(d) == a.from_version)
    if not names:
        print('bump: no components named or found at --from')
        return 2
    plans, bad = {}, []
    for n in names:
        if n not in dirs:
            bad.append('%s: no such component' % n)
            continue
        p = plan(n, dirs[n], a.version, a.level, a.milestone, a.date)
        if isinstance(p, str):
            bad.append('%s: %s' % (n, p))
        else:
            plans[n] = p
    if bad:
        print('bump: nothing written:\n  ' + '\n  '.join(bad))
        return 1
    for n, files in sorted(plans.items()):
        d = dirs[n]
        print('%-20s %s -> %s %s' % (n, current_version(d), a.level, a.version))
        if not a.dry_run:
            for f, text in files.items():
                (d / f).write_text(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
