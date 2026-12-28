"""The README and convention scans of the release check (review 2026-12-13-agent-workability,
recommendations B2, B5 and B18). Each function takes one component and returns its findings
as (check, item) pairs; check_release.py holds them against ratchet.json.

  files        `## Files` against the directory, both ways (B2)
  names-line   the `Names:` line is present and true (B5)
  identifiers  backticked names, paths and test names in the README resolve (B5)
  matrices     the README links each compliance matrix whose Scope names it (B5)
  headings     second-level headings come from HEADINGS, in its order (B18)
  test-files   tests/*.cpp are named for the component (B18)
  config-valid a public `*config` struct has a valid() beside it (B18)
  case-counts  each "(N cases)" README.md or tests/README.md states for a test is the
               number of TEST_CASEs in its sources, counted in the text (no binary)
  freestanding a library or driver of headers alone is compiled by a freestanding build
               (probe_checks.py)
"""
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools' / 'check-release'))
import cmake_tests  # noqa: E402
import probe_checks  # noqa: E402
import registry  # noqa: E402

# A "## Files" section is required above this many headers plus src/ files.
FILES_THRESHOLD = 3

# The fixed set of second-level README headings, in order (B18; the new-library skill's
# README template, with the driver form of the ownership title). Topic sections are
# third-level headings under the nearest of these.
HEADINGS = ('Files', ('Ownership, cancellation, allocation', 'Ownership, interrupts, allocation'),
            'Limits and frames', 'Known hazards', 'Not supported', 'Verification', 'Benchmarks')

# One remedy and one example per check, printed once under the failures (B17).
REMEDY = {
    'files': 'list every header and src/ file in "## Files", one line each '
             '(`` - `src/x.cpp`: what it holds ``), and only files that exist; '
             'example: libraries/net/phy/README.md',
    'names-line': 'add one line "Names: target `vtr::<name>`, include `<vtr/<dir>/...>`, '
                  'namespace `vtr::<ns>`." that matches the CMake target, the include '
                  'directory and the namespace the headers open (a board platform without '
                  'include/: "Names: images `a`, `b`."); example: '
                  'libraries/io/async-io/README.md',
    'identifiers': 'correct or remove the name; a name that is generated, external or '
                   'mentioned as absent goes under "known" in tools/check-release/ratchet.json '
                   'with the reason; example: libraries/net/netstack/README.md '
                   '(`stack_limits::path_mtus`)',
    'matrices': 'name each matrix whose "Scope:" line names the component, on a line '
                '"Compliance matrices (`research/protocols/compliance/`): `rfc768.md`, ..." '
                'under "Footprint gate:"; example: libraries/net/udp/README.md',
    'headings': 'use only the second-level headings %s, in that order; make a topic '
                'section a "###" under the nearest; example: libraries/net/phy/README.md'
                % ', '.join(h if isinstance(h, str) else ' or '.join(h) for h in HEADINGS),
    'test-files': 'name a test source tests/<component>_<topic>.cpp (dashes as underscores); '
                  'example: libraries/net/tcp/tests/tcp_test.cpp',
    'config-valid': 'give the struct `[[nodiscard]] bool valid() const noexcept` (or a '
                    '`valid(const X&)`) saying which values it refuses, and test it; '
                    'example: two_dac::valid in libraries/time/servo/include/vtr/servo/two_dac.hpp',
    'case-counts': 'write the number of TEST_CASEs the test\'s sources hold (`check.py list '
                   'NAME` lists them), or drop the count; example: libraries/net/web/README.md',
    'freestanding': 'instantiate the component in a file of tests/freestanding/ that the root '
                    'CMakeLists.txt gives vtr_freestanding_probe (its target too), and build '
                    'that on qemu-cortex-m and qemu-riscv32; example: '
                    'tests/freestanding/time_probe.cpp',
}

# The checks whose findings end with a change of the code or its tests; an edit of the README
# ends any other's (plan/phase-12l-usage.md, "What each component gets").
CODE_ONLY = ('test-files', 'config-valid', 'freestanding')

# C++ words that look like identifiers and are not the project's to define.
KEYWORDS = frozenset(('co_await', 'co_yield', 'co_return', 'static_assert', 'static_cast',
                      'reinterpret_cast', 'const_cast', 'dynamic_cast', 'thread_local',
                      'alignas', 'alignof', 'noexcept', 'decltype', 'consteval', 'constexpr',
                      'constinit', 'nullptr', 'char8_t', 'char16_t', 'char32_t', 'wchar_t'))


def source_files(d):
    """The component's headers and src/ files, as paths from the component directory."""
    return sorted(str(f.relative_to(d)) for sub in ('include', 'src') if (d / sub).is_dir()
                  for f in (d / sub).rglob('*') if f.is_file())


def section(text, title):
    m = re.search(r'^## ' + re.escape(title) + r'\n(.*?)(?=^## |\Z)', text, re.M | re.S)
    return m.group(1) if m else None


def strip_code(text):
    """The README without fenced code blocks (their contents are examples, not claims)."""
    return re.sub(r'^```.*?^```', '', text, flags=re.M | re.S)


def files_findings(d, text):
    """B2: every header and src/ file is named in "## Files", and every path it names exists."""
    files = source_files(d)
    sec = section(text, 'Files')
    if sec is None:
        return [('files', 'no Files section')] \
            if len(files) > FILES_THRESHOLD else []
    named = set(re.findall(r'`([^`\s]+)`', sec))
    # A header may be named from the component, from include/, or from include/vtr/<dir>/.
    out = [('files', 'does not name ' + f) for f in files
           if not {f, f.removeprefix('include/'), re.sub(r'^include/vtr/[^/]+/', '', f)} & named]
    own = [str(f.relative_to(d)) for f in d.rglob('*') if f.is_file() or f.is_dir()]
    for tok in sorted(named):
        if not ('/' in tok or re.search(r'\.(hpp|cpp|h|c|S|ld|py)$', tok)) or \
                re.search(r'[*<>{}$]|\.\.\.|/\d', tok):
            continue
        # From the component, include/ or the root; a tail of one of its own paths
        # (`detail/x.hpp`, `server.hpp`); or another component's header (`vtr/core/x.hpp`).
        p = tok.rstrip('/')
        if any((base / p).exists() for base in (d, d / 'include', ROOT)) or \
                any(f == p or f.endswith('/' + p) for f in own) or \
                (p.startswith('vtr/') and any(ROOT.glob('*/*/*/include/' + p))) or \
                (p.startswith('vtr/') and any(ROOT.glob('hal/*/include/' + p))):
            continue
        out.append(('files', 'names %s, which does not exist' % tok))
    return out


def names_line_findings(comp, d, text):
    """B5: `Names: target ..., include ..., namespace ...` is present and matches the code.
    A platform with no include/ (a board composition: images only) names its images
    instead, `Names: images `a`, `b`.`, each a NAME its CMakeLists.txt defines."""
    m = re.search(r'^Names: (.*(?:\n(?!\n).*)*)', text, re.M)
    if not m:
        return [('names-line', 'no Names: line')]
    line, out = m.group(1), []
    if comp.get('kind') == 'header-set':
        # No target: its include directories (one per host part, `*/include/`) and the
        # namespace its headers open.
        inc = re.search(r'include\s+`<(vtr/[\w/.-]+?)/?(?:\.\.\.)?>`', line)
        if not inc or not any((p / inc.group(1)).exists() for p in d.glob('*/include')):
            out.append(('names-line', 'include is not a directory or header under */include/'))
        ns = re.search(r'namespace\s+`vtr::(\w+)`', line)
        opened = {n for p in d.glob('*/include/**/*.hpp')
                  for n in re.findall(r'^namespace vtr::(\w+)', p.read_text(errors='replace'),
                                      re.M)}
        if not ns or ns.group(1) not in opened:
            out.append(('names-line', 'namespace is not one the headers open (%s)' %
                        (', '.join(sorted(opened)) or 'vtr')))
        return out
    if comp.get('kind') == 'platform' and not (d / 'include').is_dir():
        images = re.findall(r'`([\w-]+)`', line) if line.startswith('images ') else []
        if not images:
            return [('names-line', 'a platform without include/ names its images')]
        cm = (d / 'CMakeLists.txt').read_text() if (d / 'CMakeLists.txt').exists() else ''
        defined = set(re.findall(r'\(NAME\s+([\w-]+)', cm))
        return [('names-line', 'image %s is not defined in CMakeLists.txt' % i)
                for i in images if i not in defined]
    target = re.search(r'target\s+`vtr::([\w-]+)`', line)
    if not target or target.group(1) != comp['name']:
        out.append(('names-line', 'target is not `vtr::%s`' % comp['name']))
    inc = re.search(r'include\s+`<(vtr/[\w/.-]+?)/?(?:\.\.\.)?>`', line)
    if not inc or not (d / 'include' / inc.group(1)).exists():
        out.append(('names-line', 'include is not a directory or header under include/'))
    ns = re.search(r'namespace\s+`(vtr(?:::\w+)*)`', line)
    rx = registry.namespace_of(d)
    opened = set(re.findall(r'\w+', rx[5:])) - {'vtr'} if rx else set()
    if not ns or (ns.group(1) != 'vtr' and ns.group(1).split('::')[1] not in opened):
        out.append(('names-line', 'namespace is not one the headers open (%s)' %
                    (', '.join(sorted(opened)) or 'vtr')))
    return out


class Tree:
    """What a README's names are looked up in: every word of the tracked code, CMake and
    tool files, the tracked paths, the test names and the preset names."""

    def __init__(self, tests, presets, sources=None):
        # sources: {test: its executable's source paths}, for case-counts.
        self.tests, self.presets, self.sources = tests, presets, sources or {}
        files = subprocess.run(['git', 'ls-files'], cwd=ROOT, capture_output=True,
                               text=True, check=True).stdout.split()
        self.files = files
        self.probed = probe_checks.Probed(ROOT, files)
        self.top = {f.split('/')[0] for f in files}
        found = set()  # taken apart below, each once: a word is in the tree a hundred times
        for f in files:
            # Not ratchet.json: its "known" names would resolve themselves.
            if f.split('/')[0] in ('research', 'plan', 'design') or \
                    f == 'tools/check-release/ratchet.json' or not re.search(
                    r'(\.(hpp|cpp|h|c|S|cmake|py|json|ld|sh|dts)|CMakeLists\.txt)$', f):
                continue
            try:
                text = (ROOT / f).read_text(errors='ignore')
            except OSError:
                continue
            found.update(re.findall(r'[A-Za-z_~][\w.-]*\w|[A-Za-z_]', text))
        self.words = found.union(*(re.split(r'[.-]', w) for w in found))

    def has_test(self, s):
        return s in self.tests or s + '_1' in self.tests or s + '_replay' in self.tests

    def has_path(self, s, d):
        p = s.rstrip('/')
        if any((base / p).exists() for base in (d, d / 'include', ROOT)):
            return True
        return any(('/' + f).endswith('/' + p) or ('/' + p + '/') in '/' + f for f in self.files)


def unresolved_names(d, text, tree):
    """B5: the backticked names of a README that nothing in the tree defines."""
    out = []
    for tok in re.findall(r'`([^`\n]+)`', strip_code(text)):
        s = re.sub(r'^<(.*)>$', r'\1', tok.strip())
        call = bool(re.search(r'\(.*\)$', s))
        s = re.sub(r'<.*>$', '', re.sub(r'\(.*\)$', '', s))
        if tree.has_test(s) or s in tree.presets:
            continue
        if '/' in s:
            if re.search(r'[*<>{}$ ]|\.\.\.|/\d', s) or s.split('/')[0] not in \
                    tree.top | {'vtr', 'include', 'src', 'tests', 'fuzz', 'benchmarks',
                                'examples', 'detail'}:
                continue
            if not tree.has_path(s, d):
                out.append(tok)
        elif re.fullmatch(r'~?[A-Za-z_]\w*(::~?[A-Za-z_]\w*)*', s) and s not in KEYWORDS:
            # A single word without `_`, `::` or a call is too often English or another
            # project's name to check; so is an UPPER_CASE or camelCase one.
            if '::' in s or call or re.fullmatch(r'[a-z][a-z0-9]*(_[a-z0-9]+)+', s):
                if s.split('::')[-1] not in tree.words:
                    out.append(tok)
    return [('identifiers', t) for t in dict.fromkeys(out)]


def matrix_scopes(components, directory=ROOT / 'research/protocols/compliance'):
    """{component name: [matrix stem]} from each compliance matrix's "Scope:" line: the
    component names, `libraries/...` paths and `ns::name`s it backticks. A namespace that
    several components open is that of the one the others share it with (registry.json)."""
    names = {c['name']: pathlib.Path(c['dir']) for c in components}
    by_ns = {}
    for n, d in names.items():
        if n in registry.SHARED:
            continue
        rx = registry.namespace_of(d)
        if rx and '(' not in rx:
            by_ns.setdefault(rx[5:-2], n)
    out = {}
    for f in sorted(pathlib.Path(directory).glob('*.md')):
        scope = re.search(r'^Scope:(.*?)(?=\n\n|\n\|)', f.read_text(), re.M | re.S)
        for tok in re.findall(r'`([^`]+)`', scope.group(1) if scope else ''):
            hits = []
            if tok in names:
                hits = [tok]
            elif tok.startswith(('libraries/', 'hal/')):
                p = ROOT / tok
                hits = [n for n, d in names.items() if p == d or d in p.parents]
            elif '::' in tok:
                parts = tok.split('::')
                head = parts[1] if parts[0] == 'vtr' and len(parts) > 1 else parts[0]
                hits = [by_ns[head]] if head in by_ns else []
            for h in hits:
                out.setdefault(h, [])
                if f.stem not in out[h]:
                    out[h].append(f.stem)
    return out


def matrix_findings(comp, text, scopes):
    """B5: the README names every matrix whose Scope names the component, as a link or a
    backticked path."""
    return [('matrices', 'does not link %s.md' % stem) for stem in scopes.get(comp['name'], ())
            if not re.search(r'(?<![\w.-])' + re.escape(stem) + r'\.md\b', text)]


def heading_findings(text):
    """B18: second-level headings from HEADINGS, in its order."""
    rank = {}
    for i, h in enumerate(HEADINGS):
        for title in ((h,) if isinstance(h, str) else h):
            rank[title] = i
    out, last = [], (-1, None)
    for h in re.findall(r'^## (.+?)\s*$', strip_code(text), re.M):
        if h not in rank:
            out.append(('headings', h))
        elif rank[h] < last[0]:
            out.append(('headings', '%s after %s' % (h, last[1])))
        else:
            last = (rank[h], h)
    return out


def test_file_findings(comp, d):
    """B18: each tests/*.cpp starts with the component's name (`tcp_test.cpp`,
    `mdns6_test.cpp`)."""
    stem = re.escape(comp['name'].replace('-', '_'))
    t = d / 'tests'
    return [('test-files', 'tests/' + f.name) for f in sorted(t.glob('*.cpp'))
            if not re.match(stem + r'\d*(_|$)', f.stem)] if t.is_dir() else []


def _body(text, start):
    depth = 0
    for j in range(start, len(text)):
        if text[j] == '{':
            depth += 1
        elif text[j] == '}':
            depth -= 1
            if depth == 0:
                return text[start:j]
    return text[start:]


def config_findings(d):
    """B18: a public struct named *config has a valid() member, a free valid(const X&), or,
    for a configuration given as a derived type's static members (log's `config`), a
    `template <std::derived_from<X> C> ... valid(const C&)`."""
    headers = sorted(d.glob('include/**/*.hpp'))
    texts = {h: h.read_text(errors='replace') for h in headers}
    every = '\n'.join(texts.values())
    out = []
    for h, t in texts.items():
        for m in re.finditer(r'^\s*struct\s+(\w*config)\b[^;{(]*\{', t, re.M):
            name = m.group(1)
            if re.search(r'\bvalid\s*\(\s*\)\s*const', _body(t, m.end() - 1)) or re.search(
                    r'\bvalid\s*\(\s*(const\s+)?([\w:]*::)?' + name + r'\b', every) or re.search(
                    r'derived_from<\s*' + name + r'\s*>\s*(\w+)\s*>[^;{(]*\bvalid\s*\(\s*'
                    r'(const\s+)?\1\b', every):
                continue
            out.append(('config-valid', '%s %s' % (h.relative_to(d / 'include'), name)))
    return out


CASES_RX = re.compile(r'\((\d+) cases?\)')
def list_items(text):
    """(start, end, text) of each list item: its first line and the lines indented deeper
    that continue it, up to a blank line, a line indented no deeper, or a nested item
    (itself an item)."""
    lines = text.split('\n')
    starts = [0]
    for line in lines:
        starts.append(starts[-1] + len(line) + 1)
    for i, line in enumerate(lines):
        m = re.match(r'([ \t]*)- (.*)', line)
        if not m:
            continue
        j = i + 1
        while j < len(lines) and lines[j].strip() and \
                len(lines[j]) - len(lines[j].lstrip()) > len(m.group(1)) and \
                not re.match(r'[ \t]*- ', lines[j]):
            j += 1
        yield starts[i], starts[j] - 1, '\n'.join([m.group(2)] + lines[i + 1:j])


def stated_counts(text):
    """(name, cases claimed) for each "(N cases)" a README ties to a test: a backticked
    name directly before it (`` `x_test.cpp` (17 cases) ``), or the backticked name a list
    item starts with when the item states one count (`` - `web_test`: ... (26 cases). ``)."""
    text = strip_code(text)
    out, led = [], []
    for start, end, item in list_items(text):
        lead, counts = re.match(r'`([^`\n]+)`', item), CASES_RX.findall(item)
        if lead and len(counts) == 1:
            # The count is the leading test's, even after another backticked name
            # (`` ..., `binds_state` (20 cases). `` in web_bind_test's item).
            out.append((lead.group(1), int(counts[0])))
            led.append((start, end))
    for m in re.finditer(r'`([^`\n]+)` \((\d+) cases?\)', text):
        if not any(a <= m.start() < b for a, b in led):
            out.append((m.group(1), int(m.group(2))))
    return out


def case_count_findings(d, sources):
    """Each "(N cases)" that README.md or tests/README.md states for a test (stated_counts)
    equals the TEST_CASEs in that test's sources (`sources`: cmake_tests.test_sources), or
    in the named file of the component; a name that is neither is not checked."""
    out = []
    for readme in (d / 'README.md', d / 'tests' / 'README.md'):
        if not readme.is_file():
            continue
        for name, claimed in stated_counts(readme.read_text()):
            files = sources.get(name) or ([d / name] if (d / name).is_file() else None)
            if not files:
                continue
            have = sum(len(list(cmake_tests.case_names(pathlib.Path(f).read_text(
                errors='replace')))) for f in files if pathlib.Path(f).is_file())
            if have != claimed:
                out.append(('case-counts', '%s: `%s` states %d, its sources hold %d' % (
                    readme.relative_to(d), name, claimed, have)))
    return out


def findings(comp, tree, scopes):
    """Every README and convention finding for one component."""
    d = pathlib.Path(comp['dir'])
    readme = d / 'README.md'
    text = readme.read_text() if readme.exists() else ''
    out = files_findings(d, text)
    if text:
        out += names_line_findings(comp, d, text)
        out += unresolved_names(d, text, tree)
        out += matrix_findings(comp, text, scopes)
        out += heading_findings(text)
    out += case_count_findings(d, tree.sources)
    out += test_file_findings(comp, d)
    out += config_findings(d)
    out += tree.probed.findings(comp['name'])
    return out
