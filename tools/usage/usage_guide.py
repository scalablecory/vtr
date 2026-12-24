"""One component's usage guide (USAGE.md) and the examples it shows: what usage.py and
check_release.py read from them. The shape is .claude/skills/new-library/usage-template.md's.

A code block of a guide is a copy of an example. The line above its fence names the source:

    <!-- example: examples/first.cpp -->          the whole file
    <!-- example: examples/first.cpp#limits -->   the lines between `// guide: limits` and
                                                  `// guide: end` in it (`# guide:` in a
                                                  script), their common indentation removed
    <!-- output: examples/first.out -->           an expected output, always whole

The `guide:` lines themselves are never shown. Every function takes the component's
directory or the guide's text; none reads anything else."""
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import run_example  # noqa: E402

FIRST = 'A first program'
WRONG = 'When it goes wrong'
TESTING = 'Testing your program'
STANDS = 'Where it stands'
FIXED = (FIRST, WRONG, TESTING, STANDS)
GRADES = ('shippable', 'informed demo')
POINTS = 5  # the rubric's points (plan/phase-12l-usage.md)

TITLE = re.compile(r'^# ([\w-]+): (\S.*)$', re.M)
GRADE = re.compile(r'^Grade: \*\*([\w ]+)\*\*', re.M)
MARKER = re.compile(r'^<!-- (example|output): ([^\s#]+)(?:#([\w-]+))? -->$')
FENCE = re.compile(r'^(\s*)(`{3,}|~{3,})\s*(\w*)')
GUIDE_LINE = re.compile(r'^\s*(?://|#) guide: ([\w-]+)\s*$')
FRICTION = re.compile(r'^`([^`]+)` breaks (\d+)\b')
OUTPUT_SUFFIX = '.out'  # an example's expected output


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
    if parts[0] != 'examples' or '..' in parts:
        raise ValueError('%s is not under examples/' % b.path)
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


def block_problems(d, text):
    """A line for each code block that is not the text of the example it names."""
    out = []
    for b in blocks(text):
        if b.indent:
            out.append('line %d: indent no code block' % b.line)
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
    marker names nothing."""
    lines = text.split('\n')
    for b in reversed(blocks(text)):
        try:
            lines[b.start:b.end] = source_of(d, b).split('\n')
        except ValueError as e:
            raise ValueError('line %d: %s' % (b.line, e)) from e
    return '\n'.join(lines)


def shape_problems(name, text):
    """What the guide lacks of the template's shape."""
    out, m = [], TITLE.match(text)
    if not m or m.group(1) != name:
        out.append('its first line is not `# %s: <what it is for, in a few words>`' % name)
    found = sections(text)
    titles = [t for t, _ in found]
    missing = [t for t in FIXED if t not in titles]
    out += ['no section "%s"' % t for t in missing]
    out += ['two sections "%s"' % t for t in FIXED if titles.count(t) > 1]
    if out and missing:
        return out
    if [t for t in titles if t in FIXED] != list(FIXED) or titles[0] != FIRST or \
            titles[-1] != STANDS:
        return out + ['its sections are not in the order: %s, the tasks, %s' %
                      (FIRST, ', '.join(FIXED[1:]))]
    opening = prose(text).split('\n## ', 1)[0].split('\n', 1)
    if len(opening) < 2 or not opening[1].strip():
        out.append('no opening paragraph: the problem it solves')
    first = blocks(dict(found)[FIRST])
    if not first or first[0].kind != 'example' or first[0].region or \
            not (first[0].path or '').endswith('.cpp'):
        out.append('"%s" does not start with a whole example' % FIRST)
    elif not any(b.kind == 'output' for b in first):
        out.append('"%s" does not show what the program prints' % FIRST)
    tasks = found[1:titles.index(WRONG)]
    if not tasks:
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


def frictions(text):
    """[(the example's code, the rubric point it breaks)] of "Where it stands"."""
    found = (FRICTION.match(x) for x in items(dict(sections(text)).get(STANDS, '')))
    return [(m.group(1), int(m.group(2))) for m in found if m]


def squeeze(text):
    return ''.join(text.split())


def grade_problems(d, text):
    """What is wrong with the grade and the frictions it rests on."""
    grade = grade_of(text)
    if grade is None:
        return ['"%s" has no line `Grade: **%s**.`' % (STANDS, '** or **'.join(GRADES))]
    found = frictions(text)
    if grade == 'shippable':
        return ['shippable, and yet `%s` breaks point %d' % f for f in found]
    if not found:
        return ['an informed demo names no friction: "- `<example line>` breaks <point>: why"']
    shown = [squeeze(f.read_text(encoding='utf-8', errors='replace'))
             for f in sorted((pathlib.Path(d) / 'examples').rglob('*')) if f.is_file()]
    out = ['`%s`: no example has this line' % code for code, _ in found
           if not any(squeeze(code) in s for s in shown)]
    return out + ['`%s`: the rubric has points 1 to %d' % (code, POINTS)
                  for code, point in found if not 1 <= point <= POINTS]


def tested_examples(it):
    """[{'test', 'expected', 'files'}] for each ctest test of a CMake interpreter that ran
    (tools/cmake_tests.py) that compares an example's output: the expected output's path, and
    the paths of what it covers, the program's sources and its driver."""
    out = []
    for name in it.tests:
        words = it.words[name]
        at = next((i for i, w in enumerate(words)
                   if w.endswith('tools/usage/run_example.py')), None)
        if at is None or '--' not in words[at:]:
            continue
        rest = words[words.index('--', at) + 1:]
        files = [s for t in it.wrapped[name] for s in it.sources.get(t, ())]
        files += [w for w in rest if w.endswith('.py')]
        out.append({'test': name, 'expected': words[at + 1], 'files': files})
    return out


def example_problems(d, tested, text=''):
    """What of a component's examples no test holds to its output: every source under
    examples/, and every file that the guide `text` shows. `tested` is tested_examples' list,
    over every component and preset."""
    d = pathlib.Path(d).resolve()
    own = d / 'examples'
    files = [f for f in sorted(own.rglob('*')) if f.is_file()] if own.is_dir() else []
    shown = {d / b.path for b in blocks(text) if b.kind == 'example'}
    covered, outputs, out = set(), set(), []
    for t in tested:
        expected = pathlib.Path(t['expected'])
        if own not in expected.parents:
            continue
        outputs.add(expected)
        covered.update(pathlib.Path(f) for f in t['files'])
    if not outputs:
        return ['no example has its output checked: `OUTPUT examples/x.out` in its '
                'vtr_example']
    for f in files:
        rel = f.relative_to(d)
        if f.suffix == OUTPUT_SUFFIX:
            if f not in outputs:
                out.append('%s: no test compares it' % rel)
        elif (f in shown or f.suffix in ('.cpp', '.hpp', '.h', '.py')) and f not in covered:
            out.append('%s: no test checks its output (SOURCES and OUTPUT of a vtr_example, or '
                       'its DRIVER)' % rel)
    out += ['%s does not exist' % f.relative_to(d) for f in sorted(outputs) if not f.is_file()]
    out += ['%s: it holds no word the output must have' % f.relative_to(d)
            for f in sorted(outputs) if f.is_file() and
            run_example.checks_nothing(f.read_text(encoding='utf-8'))]
    return out
