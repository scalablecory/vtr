#!/usr/bin/env python3
"""Release-criteria check (plan/rules.md, M1b item 1): fails every library or driver in the
build manifest that lacks one of the things a release needs.

    tools/check-release/check_release.py build/linux-gcc [--only NAME ...]

For each component of kind portable, driver, hosted or machine, and each directory under platforms/
(a QEMU test counts as a test, a bootable image as the example), it checks:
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
               (plan phase 7: no README lists a hazard the release notes do not)
  footprint    the footprint gate the README names is a registered test
  files        a "## Files" section naming each header and src/ file, for a component with
               more than three of them (navigability review, recommendation 4); a file
               is named by its path from the component (`src/x.cpp`) or from include/
               (`vtr/x/y.hpp`), in backticks. FILES_PENDING lists the components still
               without one.

README declarations (one line each, anywhere in the file):
  Untrusted input: <what> | none
      Untrusted input needs a fuzz target: the library's own vtr_fuzz, or the targets the
      line names in backticks (`netstack_input_fuzz`), each a registered <name>_replay test.
  Footprint gate: `<ctest name>` [, `<ctest name>` ...]
      Only the backticked names are read; other text on the line is ignored.
A gate may be registered in another preset (the image gates are kvm-x86_64 tests); the check
looks for the name in every configured preset under build/.
Prints one line per library with what is missing; exit status 1 if anything is.
"""
import argparse
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
KINDS = ('portable', 'driver', 'hosted', 'machine', 'platform')
# A "## Files" section is required above this many headers plus src/ files.
FILES_THRESHOLD = 3
# Components whose README has no "## Files" section yet: they were being edited on other
# branches when the requirement landed (plan/phase-12-storage-operability.md,
# "Navigability", the "## Files" item). Remove a name when its section is written.
FILES_PENDING = frozenset((
    'aarch64', 'aarch64-kernel', 'aarch64-uefi', 'arm', 'async-io', 'bcm2835', 'block',
    'cadence', 'crypto', 'devicetree', 'e1000', 'exfat', 'fat', 'gpsdo', 'http', 'http2',
    'mdns', 'mps2-an505', 'netstack', 'ntp', 'nvme', 'oscillator', 'partition', 'quic',
    'riscv32-virt', 'stability', 'tcp', 'tls', 'uefi-common', 'uring', 'virtio',
    'x509', 'x86_64-uefi'))


def source_files(d):
    """The component's headers and src/ files, as paths from the component directory."""
    return sorted(str(f.relative_to(d)) for sub in ('include', 'src') if (d / sub).is_dir()
                  for f in (d / sub).rglob('*') if f.is_file())


def files_section(comp, d, text):
    """What the "## Files" section is missing (navigability review, recommendation 4)."""
    files = source_files(d)
    if len(files) <= FILES_THRESHOLD or comp['name'] in FILES_PENDING:
        return []
    sec = re.search(r'^## Files\n(.*?)(?=^## |\Z)', text, re.M | re.S)
    if not sec:
        return ['README section Files (%d headers and src/ files)' % len(files)]
    named = set(re.findall(r'`([^`\s]+)`', sec.group(1)))
    return ['README Files section does not name %s' % f for f in files
            if f not in named and f.removeprefix('include/') not in named]


def registered_tests():
    names = set()
    for d in (ROOT / 'build').iterdir():
        if (d / 'CTestTestfile.cmake').exists():
            r = subprocess.run(['ctest', '--test-dir', str(d), '-N'], capture_output=True,
                               text=True)
            names.update(re.findall(r'Test\s+#\d+: (\S+)', r.stdout))
    return names


def check(comp, tests):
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
        hz = re.search(r'^## Known hazards\n(.*?)(?=^## |\Z)', text, re.M | re.S)
        for title in re.findall(r'^- \*\*(.+?)\*\*', hz.group(1) if hz else '', re.M):
            if title.rstrip('.:').lower() not in entry.lower():
                missing.append('release notes for %s do not name the hazard "%s"' %
                               (version.group(1), title.rstrip('.:')))
    for title, pat in (('ownership', r'^## .*[Oo]wnership'), ('Not supported', r'^## Not supported'),
                       ('Verification', r'^## Verification')):
        if not re.search(pat, text, re.M):
            missing.append('README section ' + title)
    missing += files_section(comp, d, text)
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
        if not names:
            missing.append('README "Footprint gate:" names no test in backticks')
        for name in names:
            if name not in tests:
                missing.append('footprint gate %s (not a registered test)' % name)
    return missing


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('build', help='a configured build directory (for its manifest)')
    ap.add_argument('--only', nargs='*', default=None)
    a = ap.parse_args()
    manifest = json.loads((pathlib.Path(a.build) / 'vtr-manifest.json').read_text())
    tests = registered_tests()
    # Platforms are libraries only in the freestanding build; check their directories
    # directly. Their example is a bootable image and their tests may run under QEMU.
    platforms = [{'name': d.name, 'dir': str(d), 'kind': 'platform'}
                 for d in sorted((ROOT / 'platforms').iterdir())
                 if (d / 'CMakeLists.txt').exists()]
    bad = 0
    for comp in sorted(manifest, key=lambda c: c['name']) + platforms:
        if comp['kind'] not in KINDS or (a.only and comp['name'] not in a.only):
            continue
        missing = check(comp, tests)
        if missing:
            bad += 1
            print('[FAIL] %-18s %s' % (comp['name'], '; '.join(missing)))
        else:
            print('[ok]   %s' % comp['name'])
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
