"""One component's usage guide (USAGE.md) and the examples it shows: what usage.py and
check_release.py read from them. The shape is .claude/skills/new-library/usage-template.md's.

A code block of a guide is a copy of an example. The line above its fence names the source:

    <!-- example: examples/first.cpp -->          the whole file
    <!-- example: examples/first.cpp#limits -->   the lines between `// guide: limits` and
                                                  `// guide: end` in it (`# guide:` in a
                                                  script), their common indentation removed
    <!-- output: examples/first.out -->           an expected output, always whole
    <!-- expected: ../../x/CMakeLists.txt#boot_qemu -->   lines that the test boot_qemu of
                                                  that CMake file expects of its image; a
                                                  tier has to run it. It stands for the
                                                  output of a `vtr_example(... BOARD p)`
    <!-- example: ../../platforms/p/demo/x.cpp#a -->   an image's program that calls its
                                                  platform; the guide also has an
                                                  `expected:` block of a test of p's

The `guide:` lines themselves are never shown. A picture, `![what it shows](examples/x.svg)`,
is an example's expected output too. A component that a program only links has the short
form: the sections of SHORT. Every function takes the component's directory or the guide's
text, and reads only what the guide names and the README beside it."""
import pathlib
import re
import sys
import textwrap

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import run_example  # noqa: E402

FIRST = 'A first program'
WRONG = 'When it goes wrong'
TESTING = 'Testing your program'
STANDS = 'Where it stands'
FIXED = (FIRST, WRONG, TESTING, STANDS)
GET, WORKS = 'What you get', 'What then works'
SHORT = (GET, WORKS, STANDS)
GRADES = ('shippable', 'informed demo')
POINTS = 5  # the rubric's points (plan/phase-12l-usage.md)
# What a reader is told above the first friction (the template's sentence too).
NOTE = 'The list below is what we want to improve. What comes after "Wanted" does not exist yet.'
# The paragraph that ends a guide's first section, with the path of libraries/USAGE.md.
HOW = '[In your own program](%s#in-your-own-program): how CMake gets this library.'

TITLE = re.compile(r'^# ([\w-]+): (\S.*)$', re.M)
GRADE = re.compile(r'^Grade: \*\*([\w ]+)\*\*', re.M)
MARKER = re.compile(r'^<!-- (example|output|expected): ([^\s#]+)(?:#([\w-]+))? -->$')
# An image's program that calls the platform, which a library's example may not include.
BOARD_PROGRAM = re.compile(r'^(?:\.\./)+platforms/[\w-]+/demo/[\w-]+\.cpp$')
IMAGE = re.compile(r'!\[([^\]]*)\]\(\s*([^)\s]+)[^)]*\)')
FENCE = re.compile(r'^(\s*)(`{3,}|~{3,})\s*(\w*)')
GUIDE_LINE = re.compile(r'^\s*(?://|#) guide: ([\w-]+)\s*$')
GUIDE_START = re.compile(r'^\s*(?://|#) guide: ')
MARKS = re.compile(r'\s*<!--\s*(?:example|output|expected):')
FRICTION = re.compile(r'^`([^`]+)` breaks (\d+)\b')
GAP = re.compile(r'^"([^"]+)" breaks (\d+)\b')
GAP_WORDS = 3  # a shorter quotation says nothing of what the README states
OUTPUT_SUFFIX = '.out'  # an example's expected output, shown as text
PICTURE_SUFFIX = '.svg'  # and one shown as a picture
WIDTH = 90


class Block:
    """A fenced code block: its first body line (1-based), where the body lies in the text's
    lines, its language, its text, and what its marker names (path None without one)."""

    def __init__(self, start, end, indent, language, body, marker):
        self.line, self.start, self.end = start + 1, start, end
        self.indent, self.language, self.body = indent, language, body
        self.kind, self.path, self.region = marker.groups() if marker else (None, None, None)


def blocks(text):
    """[Block] of every fenced code block, in order; one never closed runs to the end."""
    lines, out, i = text.split('\n'), [], 0
    while i < len(lines):
        m = FENCE.match(lines[i])
        if not m:
            i += 1
            continue
        close = re.compile(r'^\s*%s{%d,}\s*$' % (re.escape(m.group(2)[0]), len(m.group(2))))
        end = next((j for j in range(i + 1, len(lines)) if close.match(lines[j])), len(lines))
        marker = MARKER.match(lines[i - 1]) if i else None
        out.append(Block(i + 1, end, m.group(1), m.group(3),
                         '\n'.join(lines[i + 1:end]), marker))
        i = end + 1
    return out


def lone_markers(text):
    """A line for each marker that has no code block right below it: nothing is shown there."""
    lines = text.split('\n')
    return ['line %d: a marker with no code block on the line below it, so nothing is shown'
            % n for n, line in enumerate(prose(text).split('\n'), 1)
            if MARKS.match(line) and not (n < len(lines) and FENCE.match(lines[n]))]


def prose(text):
    """The text with the lines of its code blocks, fences included, blank."""
    lines = text.split('\n')
    for b in blocks(text):
        for j in range(b.start - 1, min(b.end + 1, len(lines))):
            lines[j] = ''
    return '\n'.join(lines)


def sections(text):
    """[(title, body)] of the second-level sections; a body keeps its code blocks."""
    lines, shown = text.split('\n'), prose(text).split('\n')
    heads = [i for i, line in enumerate(shown) if line.startswith('## ')]
    return [(lines[i][3:].strip(), '\n'.join(lines[i + 1:j]))
            for i, j in zip(heads, heads[1:] + [len(lines)])]


def dedent(lines):
    """lines without blank ones at either end or the indentation they share."""
    while lines and not lines[0].strip():
        lines = lines[1:]
    while lines and not lines[-1].strip():
        lines = lines[:-1]
    cut = min((len(x) - len(x.lstrip()) for x in lines if x.strip()), default=0)
    return '\n'.join(x[cut:].rstrip() for x in lines)


def regions(text):
    """{name: its lines} of an example's `guide:` regions; ValueError on a bad one."""
    out, name = {}, None
    for n, line in enumerate(text.split('\n'), 1):
        m = GUIDE_LINE.match(line)
        if not m and GUIDE_START.match(line):
            raise ValueError('line %d: `%s` has more than a name; the formatter joins it with a '
                             'comment right below it: put a blank line between them' % (
                                 n, line.strip()[:40]))
        if not m:
            if name:
                out[name].append(line)
        elif m.group(1) == 'end':
            if not name:
                raise ValueError('line %d ends no `guide:` region' % n)
            name = None
        elif name:
            raise ValueError('line %d opens a region inside `guide: %s`' % (n, name))
        elif m.group(1) in out:
            raise ValueError('two regions `guide: %s`' % m.group(1))
        else:
            name = m.group(1)
            out[name] = []
    if name:
        raise ValueError('`guide: %s` has no `guide: end`' % name)
    return out


def source_of(d, b):
    """The text that block b of the guide in directory d must hold; ValueError when its
    marker is missing or names nothing."""
    if b.path is None:
        raise ValueError('no marker: a code block is an example\'s text, with '
                         '`<!-- example: examples/x.cpp -->` on the line above it')
    parts = pathlib.PurePosixPath(b.path).parts
    if (parts[0] != 'examples' or '..' in parts) and not (
            b.kind == 'example' and BOARD_PROGRAM.match(b.path)):
        raise ValueError('%s is not under examples/, nor a platform\'s demo/x.cpp' % b.path)
    if (b.kind == 'output') != b.path.endswith(OUTPUT_SUFFIX):
        raise ValueError('an `output:` marker names a %s file, an `example:` one a source'
                         % OUTPUT_SUFFIX)
    f = pathlib.Path(d) / b.path
    if not f.is_file():
        raise ValueError('%s does not exist' % b.path)
    text = f.read_text(encoding='utf-8')
    if b.kind == 'output':
        if b.region:
            raise ValueError('an output is shown whole, not a region of it')
        return text.rstrip('\n')
    try:
        found = regions(text)
    except ValueError as e:
        raise ValueError('%s: %s' % (b.path, e)) from e
    if b.region is None:
        return dedent([x for x in text.split('\n') if not GUIDE_LINE.match(x)])
    if b.region not in found:
        raise ValueError('%s has no `guide: %s`' % (b.path, b.region))
    return dedent(found[b.region])


def call_of(text, test):
    """The CMake call in text that has `NAME test`, up to its closing parenthesis, or None."""
    m = re.search(r'\bNAME\s+%s(?![\w-])' % re.escape(test), text)
    start = text.rfind('(', 0, m.start()) if m else -1
    if start < 0:
        return None
    depth, quoted = 0, False
    for i in range(start, len(text)):
        if text[i] == '"' and text[i - 1] != '\\':
            quoted = not quoted
        elif not quoted:
            depth += {'(': 1, ')': -1}.get(text[i], 0)
            if depth == 0:
                return text[start:i]
    return None


def expected_problem(d, b):
    """Why an `expected:` block is not what the test it names expects, or None."""
    f = pathlib.Path(d) / b.path
    if f.name != 'CMakeLists.txt' and f.suffix != '.cmake' or not b.region:
        return 'an `expected:` marker names a CMake file and a test: path/CMakeLists.txt#test'
    if not f.is_file():
        return '%s does not exist' % b.path
    call = call_of(f.read_text(encoding='utf-8'), b.region)
    if call is None:
        return '%s has no test named %s' % (b.path, b.region)
    says = [''.join(q.split('\\')) for q in re.findall(r'"((?:[^"\\]|\\.)*)"', call)]
    lines = [x.strip() for x in b.body.split('\n') if x.strip()]
    missing = [x for x in lines if not any(x in q for q in says)]
    if missing or not lines:
        return 'the test %s does not expect "%s"' % (b.region, missing[0] if missing else '')
    return None


def picture_problems(d, text):
    """What is wrong with the guide's pictures; that a test compares each is
    example_problems' to say."""
    out = []
    for alt, path in IMAGE.findall(prose(text)):
        parts = pathlib.PurePosixPath(path).parts
        if parts[0] != 'examples' or '..' in parts or not path.endswith(PICTURE_SUFFIX):
            out.append('%s: a picture is an example\'s output, examples/x%s'
                       % (path, PICTURE_SUFFIX))
        elif not (pathlib.Path(d) / path).is_file():
            out.append('%s does not exist' % path)
        if not alt.strip():
            out.append('%s: say in the brackets what the picture shows' % path)
    return out


def block_problems(d, text):
    """A line for each code block that is not the text of the example it names, and for each
    picture that is no example's."""
    out = picture_problems(d, text) + lone_markers(text)
    for b in blocks(text):
        if b.indent:
            out.append('line %d: indent no code block' % b.line)
            continue
        if b.kind == 'expected':
            why = expected_problem(d, b)
            out += ['line %d: %s' % (b.line, why)] if why else []
            continue
        try:
            want = source_of(d, b)
        except ValueError as e:
            out.append('line %d: %s' % (b.line, e))
            continue
        if b.body != want:
            out.append('line %d: not the text of %s%s (tools/usage/usage.py sync rewrites it)'
                       % (b.line, b.path, '#' + b.region if b.region else ''))
    # Markdown's two other ways to write code, which no marker can tie to an example.
    lines, before = prose(text).split('\n'), ''
    for n, line in enumerate(lines, 1):
        if re.match(r' {4}|\t', line) and not before.strip() and not in_list(lines, n - 1):
            out.append('line %d: indented code: use a fenced block' % n)
        if re.search(r'<pre\b', line):
            out.append('line %d: <pre>: use a fenced block' % n)
        before = line
    return out


def in_list(lines, i):
    """Whether the indented line i belongs to a list item above it."""
    for line in reversed(lines[:i]):
        if line.strip() and not line.startswith((' ', '\t')):
            return re.match(r'([-*+]|\d+\.) ', line) is not None
    return False


def synced(d, text):
    """The guide with each block's text taken from its example; ValueError on a block whose
    marker names nothing, and on a marker without a block."""
    lone = lone_markers(text)
    if lone:
        raise ValueError(lone[0])
    lines = text.split('\n')
    for b in reversed([b for b in blocks(text) if b.kind != 'expected']):
        try:
            lines[b.start:b.end] = source_of(d, b).split('\n')
        except ValueError as e:
            raise ValueError('line %d: %s' % (b.line, e)) from e
    return '\n'.join(lines)


def is_short(text):
    """Whether the guide has the short form, for a component that a program only links."""
    return any(t in (GET, WORKS) for t, _ in sections(text))


def shape_problems(name, text):
    """What the guide lacks of the template's shape."""
    out, m = [], TITLE.match(text)
    if not m or m.group(1) != name:
        out.append('its first line is not `# %s: <what it is for, in a few words>`' % name)
    opening = prose(text).split('\n## ', 1)[0].split('\n', 1)
    if len(opening) < 2 or not opening[1].strip():
        out.append('no opening paragraph: the problem it solves')
    found = sections(text)
    titles = [t for t, _ in found]
    if is_short(text):
        if titles != list(SHORT):
            out.append('the short form has the sections %s, and no other' % ', '.join(SHORT))
        elif not blocks(dict(found)[WORKS]):
            out.append('"%s" shows nothing that a test holds' % WORKS)
        return out
    count = [(t, titles.count(t)) for t in FIXED if titles.count(t) != 1]
    out += ['%s section "%s"' % ('more than one' if n else 'no', t) for t, n in count]
    if not count and ([t for t in titles if t in FIXED] != list(FIXED) or titles[0] != FIRST or
                      titles[-1] != STANDS):
        out.append('its sections are not in the order: %s, the tasks, %s' %
                   (FIRST, ', '.join(FIXED[1:])))
    # What the sections that are there lack is said too, so that one run names all.
    if FIRST in titles:
        first = blocks(dict(found)[FIRST])
        if not first or first[0].kind != 'example' or first[0].region or \
                not (first[0].path or '').endswith('.cpp'):
            out.append('"%s" does not start with a whole example' % FIRST)
        elif not any(b.kind == 'output' for b in first):
            out.append('"%s" does not show what the program prints' % FIRST)
    end = titles.index(WRONG) if WRONG in titles else len(found)
    tasks = [(t, body) for t, body in found[:end] if t not in FIXED]
    if not tasks and not count:
        out.append('no task section between "%s" and "%s"' % (FIRST, WRONG))
    out += ['the task "%s" shows no code' % t for t, body in tasks
            if not any(b.kind == 'example' for b in blocks(body))]
    return out


def grade_of(text):
    """The grade its last section states, or None."""
    found = GRADE.findall(dict(sections(text)).get(STANDS, ''))
    return found[0] if len(found) == 1 and found[0] in GRADES else None


def tagline(text):
    """What the title says the component is for."""
    m = TITLE.match(text)
    return m.group(2).strip() if m else ''


def items(body):
    """The list items of a section, each on one line."""
    out = []
    for line in prose(body).split('\n'):
        m = re.match(r'- (.*)', line)
        if m:
            out.append(m.group(1))
        elif out and line.startswith('  ') and line.strip():
            out[-1] += ' ' + line.strip()
        elif out and line.strip():
            out.append('')  # a paragraph: it continues no item
    return [x for x in out if x]


def frictions(text, form=FRICTION):
    """[(the example's code, the rubric point it breaks)] of "Where it stands"."""
    found = (form.match(x) for x in items(dict(sections(text)).get(STANDS, '')))
    return [(m.group(1), int(m.group(2))) for m in found if m]


def gaps(text):
    """[(what the README says is missing or costs too much, the point it breaks)]: a friction
    that no line of an example can show."""
    return frictions(text, GAP)


def with_note(text):
    """The guide with NOTE as a paragraph above its first friction or gap, and nowhere else
    in "Where it stands"; without it when there is none."""
    shown = prose(text).split('\n')
    if '## ' + STANDS not in shown:
        return text
    start = shown.index('## ' + STANDS)
    before, body = text.split('\n')[:start], text.split('\n')[start:]
    while NOTE in body:
        at = body.index(NOTE)
        # With the blank line after it, so that one stays between its neighbours.
        del body[at:at + (2 if body[at + 1:at + 2] == [''] else 1)]
    if frictions(text) + gaps(text):
        at = next(i for i, line in enumerate(body) if line.startswith(('- `', '- "')))
        body[at:at] = ([''] if body[at - 1].strip() else []) + [NOTE, '']
    return '\n'.join(before + body)


def note_problems(text):
    """A guide whose NOTE is missing, or there and not wanted."""
    if with_note(text) == text:
        return []
    return ['"%s" %s (tools/usage/usage.py sync repairs it)' % (
        STANDS, 'lacks the sentence above its list, or has it elsewhere'
        if frictions(text) + gaps(text) else 'has a sentence about a list that it has not')]


def with_how(text, index):
    """The guide with HOW, its link going to `index`, as the last paragraph of its first
    section, and nowhere else."""
    lines = text.split('\n')
    while True:
        shown = prose('\n'.join(lines)).split('\n')
        at = next((i for i, x in enumerate(shown) if x.startswith(HOW.split('(')[0] + '(')), None)
        if at is None:
            break
        end = next((i for i in range(at, len(shown)) if not shown[i].strip()), len(shown))
        del lines[at:end + 1]
    heads = [i for i, x in enumerate(shown) if x.startswith('## ')]
    if len(heads) < 2:
        return text  # not a guide's shape: shape_problems says so
    how = textwrap.wrap(HOW % index, WIDTH, break_long_words=False, break_on_hyphens=False)
    lines[heads[1]:heads[1]] = how + ['']
    return '\n'.join(lines)


def how_problems(text, index):
    if with_how(text, index) == text:
        return []
    return ['its first section does not end with the line that links "In your own program", '
            'or the line is elsewhere (tools/usage/usage.py sync repairs it)']


def with_files(d, text, but=()):
    """`text`, a document in directory d that is no guide, with each code block replaced by
    the whole file that the marker above it names, relative to d; ValueError on a bad one.
    A block without a marker is left as it is when its language is one of `but`."""
    lines = text.split('\n')
    for b in reversed(blocks(text)):
        if b.path is None and b.language in but:
            continue
        f = pathlib.Path(d) / (b.path or '')
        if b.kind not in ('example', 'output') or b.region or not f.is_file():
            raise ValueError('line %d: a code block is a whole file, which `<!-- example: '
                             'path -->` names on the line above it' % b.line)
        lines[b.start:b.end] = f.read_text(encoding='utf-8').rstrip('\n').split('\n')
    return '\n'.join(lines)


def squeeze(text):
    return ''.join(text.split())


def grade_problems(d, text):
    """What is wrong with the grade and the frictions it rests on."""
    grade, out = grade_of(text), []
    if grade is None:
        out.append('"%s" has no line `Grade: **%s**.`' % (STANDS, '** or **'.join(GRADES)))
    found, missing = frictions(text), gaps(text)
    if grade == 'shippable':
        return ['shippable, and yet `%s` breaks point %d' % f for f in found + missing]
    if grade and not found + missing:
        out.append('an informed demo names no friction: "- `<example line>` breaks <point>: why"')
    readme = pathlib.Path(d) / 'README.md'
    says = squeeze(readme.read_text(encoding='utf-8')) if readme.is_file() else ''
    shown = [squeeze(f.read_text(encoding='utf-8', errors='replace'))
             for f in sorted((pathlib.Path(d) / 'examples').rglob('*')) if f.is_file()]
    out += ['`%s`: no example has this line' % code for code, _ in found
            if not any(squeeze(code) in s for s in shown)]
    out += ['"%s": README.md does not say this' % gap for gap, _ in missing
            if squeeze(gap) not in says]
    out += ['"%s": quote enough of README.md to say what is missing' % gap
            for gap, _ in missing if len(gap.split()) < GAP_WORDS]
    return out + ['`%s`: the rubric has points 1 to %d' % (code, POINTS)
                  for code, point in found + missing if not 1 <= point <= POINTS]


def tested_examples(it):
    """[{'test', 'expected', 'files'}] for each ctest test of a CMake interpreter that ran
    (tools/cmake_tests.py) that compares an example's output: the expected output's path, and
    the paths of what it covers, the program's sources and its driver. Then one entry with
    neither test nor output, for the sources of every `vtr_example(... BOARD p)`: a build
    holds them. A page in a browser (tools/browser/run_page.py) has its output after
    `--expect`, and covers the files that it is given and its modules' sources."""
    board = it.global_properties.get('VTR_BOARD_EXAMPLES', '')
    out = [{'test': None, 'expected': None, 'files': board.split(';')}] if board else []
    for name in it.tests:
        words = it.words[name]
        if '--expect' in words and any(w.endswith('tools/browser/run_page.py') for w in words):
            files = [s for t in it.wrapped[name] for s in it.sources.get(t, ())]
            files += [words[i + 2] for i, w in enumerate(words) if w == '--mount']
            out.append({'test': name, 'expected': words[words.index('--expect') + 1],
                        'files': files})
            continue
        at = next((i for i, w in enumerate(words)
                   if w.endswith('tools/usage/run_example.py')), None)
        if at is None or '--' not in words[at:]:
            continue
        dashes = words.index('--', at)
        rest = words[dashes + 1:]
        files = [s for t in it.wrapped[name] for s in it.sources.get(t, ())]
        files += [w for w in rest if w.endswith('.py')]
        # The output stands last before the dashes: options such as --status 1 come first.
        out.append({'test': name, 'expected': words[dashes - 1], 'files': files})
    return out


def tier_tests(it, select):
    """An entry like those of tested_examples, with neither output nor files, for each test
    of a CMake interpreter that ran which a tier runs: `select` is the preset's ctest
    selection in tools/ci/run.py (its PRESETS), None when no tier runs the preset."""
    rules = list(zip(select[::2], select[1::2])) if select else []

    def runs(name):
        return name not in it.disabled and all(
            any(re.search(rx, x) for x in (it.labels.get(name, ()) if 'L' in flag else (name,)))
            != flag.endswith('E') for flag, rx in rules)
    return [{'test': n, 'expected': None, 'files': []} for n in it.tests if runs(n)] \
        if rules else []


def example_problems(d, tested, text=''):
    """What of a component's examples no test holds to its output: every source under
    examples/, every file that the guide `text` shows, and each `expected:` block. `tested`
    is the lists of tested_examples and tier_tests, over every component and preset."""
    d = pathlib.Path(d).resolve()
    own = d / 'examples'
    files = [f for f in sorted(own.rglob('*')) if f.is_file()] if own.is_dir() else []
    shown = {d / b.path for b in blocks(text) if b.kind == 'example'}
    images = [b.region for b in blocks(text) if b.kind == 'expected']
    covered, outputs = set(), set()
    for t in tested:
        if t['expected'] is None:
            covered.update(pathlib.Path(f) for f in t['files'])
            continue
        expected = pathlib.Path(t['expected'])
        if own not in expected.parents:
            continue
        outputs.add(expected)
        covered.update(pathlib.Path(f) for f in t['files'])
    # An image's test can be the evidence: then there is no example, or a board's code alone,
    # which a build must hold as below.
    if not outputs and not images:
        return ['no example has its output checked: `OUTPUT examples/x.out` in its '
                'vtr_example']
    in_tiers = {t['test'] for t in tested if t['expected'] is None}
    out = ['no tier runs the test %s, so nothing checks what the guide shows of it' % name
           for name in images if name not in in_tiers]
    # An image's program among the examples is held by the CMake file that boots the image.
    boots = [d / b.path for b in blocks(text) if b.kind == 'expected' and b.region in in_tiers]
    named = '\n'.join(f.read_text(encoding='utf-8') for f in boots if f.is_file())
    covered.update(f for f in files if re.search(
        r'/%s(?![\w.-])' % re.escape('/'.join(f.parts[-3:])), named))
    booted = [b.path.rpartition('/')[0] for b in blocks(text) if b.kind == 'expected']
    out += ['%s: the guide shows nothing that a test of its platform expects (`expected:`)'
            % b.path for b in blocks(text) if b.kind == 'example' and
            BOARD_PROGRAM.match(b.path) and b.path.partition('/demo/')[0] not in booted]
    for f in files:
        rel = f.relative_to(d)
        if f.suffix in (OUTPUT_SUFFIX, PICTURE_SUFFIX):
            if f not in outputs:
                out.append('%s: no test compares it' % rel)
        elif (f in shown or f.suffix in ('.cpp', '.hpp', '.h', '.py')) and f not in covered:
            out.append('%s: no test checks its output (SOURCES and OUTPUT of a vtr_example, or '
                       'its DRIVER)' % rel)
    out += ['%s does not exist' % f.relative_to(d) for f in sorted(outputs) if not f.is_file()]
    out += ['%s: it holds no word the output must have' % f.relative_to(d)
            for f in sorted(outputs) if f.is_file() and
            run_example.checks_nothing(f.read_text(encoding='utf-8'))]
    # `git diff --check` refuses such a line, in the output and in the guide that shows it.
    out += ['%s:%d: the line ends in a space: have the program print none' %
            (f.relative_to(d), n) for f in sorted(outputs) if f.is_file()
            for n, line in enumerate(f.read_text(encoding='utf-8').split('\n'), 1)
            if line != line.rstrip()]
    return out
