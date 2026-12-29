"""What changed inside a file, for `--since`: a C, C++ or Python file is split into its
functions (a TEST_CASE is one) and the rest, its file scope, and two versions are compared
piece by piece. Comments and indentation do not count."""
import ast
import collections
import functools
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                'size'))
import size_check  # noqa: E402  its scanner finds the function bodies of a C++ file

C_FAMILY = ('.cpp', '.cc', '.c', '.hpp', '.h', '.ipp', '.inc')
# A C or C++ comment, or a string or character literal it must not start inside.
C_TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)

# File-scope declarations that change nothing for the code beside them when they are added,
# as a type of a new name does not (Delta). Any other may: a macro, an object, a
# specialization.
HARMLESS = {
    'c': re.compile(r'#\s*include\b|\}\s*;?$|\{$|(?:inline\s+)?namespace\b[^;=]*$|'
                    r'(?:(?:static|inline)\s+)*constexpr\b.*;$|static_assert\b'),
    'py': re.compile(r'(?:from\s+\S+\s+)?import\s|class\s'),
}
TYPE = re.compile(r'\s*(?:template\s*<(?!\s*>).*>\s*)?(?:struct|class|union|enum(?:\s+class)?)'
                  r'\s+(\w+)\s*(?:final\s*)?(?:[:{][^;]*)?(?:\{.*)?$')
# Methods unittest calls around the tests of a class or module without being named by one.
HOOKS = {'setUp', 'tearDown', 'setUpClass', 'tearDownClass', 'setUpModule', 'tearDownModule',
         'load_tests', 'run', 'asyncSetUp', 'asyncTearDown'}


Units = collections.namedtuple('Units', 'functions scope where')
Units.__doc__ = """A file split up: `functions` {(name, nth of that name): text}, `scope` the
file-scope lines, `where` [(first line, last line, key)] of the functions."""


def squeeze(text):
    """`text` without blank lines and indentation (spaces inside a line may be a string's)."""
    return '\n'.join(l.strip() for l in text.splitlines() if l.strip())


def split(path, text):
    """The Units of `text` (the file `path`'s), or None when it cannot be split: another
    kind of file, or a Python file that does not parse. One text is split once for all who ask,
    so nobody changes what this gives."""
    if path.endswith('.py'):
        return split_python(text)
    return split_c(text) if path.endswith(C_FAMILY) else None


@functools.cache
def split_python(text):
    try:
        module = ast.parse(text)
    except (SyntaxError, ValueError):
        return None
    functions, scope, where, count = {}, [], [], collections.Counter()

    def walk(body, prefix):
        for n in body:
            if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef)):
                name = prefix + n.name
                key = (name, count[name])
                count[name] += 1
                functions[key] = ast.unparse(n)
                where.append((min([n.lineno] + [d.lineno for d in n.decorator_list]),
                              n.end_lineno, key))
            elif isinstance(n, ast.ClassDef):
                scope.append('class ' + prefix + ast.unparse(
                    ast.ClassDef(name=n.name, bases=n.bases, keywords=n.keywords,
                                 body=[ast.Pass()], decorator_list=n.decorator_list,
                                 type_params=[])).replace('\n', ' '))
                walk(n.body, prefix + n.name + '.')
            elif not (isinstance(n, ast.Expr) and isinstance(n.value, ast.Constant)
                      and isinstance(n.value.value, str)):  # a docstring is a comment
                scope.append(prefix + ast.unparse(n).replace('\n', '\\n'))
    walk(module.body, '')
    return Units(functions, scope, where)


def strip_comments(text):
    """C or C++ `text` with each comment a space, its line ends kept. A file with a raw
    string keeps them: `//` inside the literal is no comment, and a change there counts."""
    if 'R"' in text:
        return text
    return C_TOKEN.sub(lambda m: m.group(0) if m.group(0)[0] in '"\'' else
                       ' ' + '\n' * m.group(0).count('\n'), text)


@functools.cache
def split_c(text):
    text = strip_comments(text)
    lines = text.split('\n')
    blanked = size_check.blank(text)
    types = type_lines(blanked[0].split('\n'))
    functions, scope, where, count = {}, [], [], collections.Counter()
    done = 0  # the lines given to a function or the scope

    def outside(first, last):
        """The scope lines `first` to `last`, a declaration over several lines joined, a
        type's members after `NAME: `."""
        joined = False
        for i in range(first, last + 1):
            line = lines[i - 1].strip()
            if not line:
                continue
            if joined and not line.startswith('#'):
                scope[-1] += ' ' + line
            else:
                scope.append(types.get(i, '') + line)
            joined = line.endswith('\\') if scope[-1].startswith('#') else \
                not re.search(r'[;{}:]$', line)
    for name, first, last in sorted(size_check.functions(text, blanked), key=lambda s: s[1:]):
        name = types.get(first, '').replace(': ', '::') + name
        if first <= done:
            continue  # it starts on the line another ended on: part of that one
        # Its head goes back to the line after the declaration before it.
        while first - 1 > done and lines[first - 2].strip() and not re.search(
                r'[;{}]\s*$|\w\s*:\s*$|^\s*#', lines[first - 2]):
            first -= 1
        key = (name, count[name])
        count[name] += 1
        functions[key] = squeeze('\n'.join(lines[first - 1:last]))
        where.append((first, last, key))
        outside(done + 1, first - 1)
        done = last
    outside(done + 1, len(lines))
    return Units(functions, scope, where)


def type_lines(code):
    """{line number: 'NAME: '} of the lines of each type defined in `code` (lines without
    comments and literals), its closing one left out: `} object;` is not the type's. A
    specialization is no type of its own."""
    out, depth, name, floor = {}, 0, None, 0
    for i, line in enumerate(code, 1):
        if name is None:
            m = TYPE.match(line)
            if m:
                name, floor = m.group(1) + ': ', depth
        opened = depth + line.count('{')
        depth = opened - line.count('}')
        if name is not None:
            if depth > floor or '{' not in line and '}' not in line and ';' not in line:
                out[i] = name
            else:
                if opened > depth and '{' in line and re.search(r'\}\s*;\s*$', line):
                    out[i] = name  # a type on one line
                name = None
    return out


def is_case(key):
    """Whether a function is a test: a TEST_CASE, or a method named test..."""
    return key[0].startswith('TEST_CASE(') or key[0].rsplit('.', 1)[-1].startswith('test')


def additions(old, new):
    """The lines of `new` added to `old`, or None when a line of `old` is gone or moved."""
    i, extra = 0, []
    for line in new:
        if i < len(old) and line == old[i]:
            i += 1
        else:
            extra.append(line)
    return extra if i == len(old) else None


class Delta:
    """The difference between two versions of a file: `changed`, the functions changed or
    gone; `gained`, those new; `scope`, whether file-scope code changed or went; `added`,
    whether it only gained lines; `reaches`, whether what was gained may change what the old
    code does (see HARMLESS; a function the old text already named: an overload, an
    override, a hook)."""

    def __init__(self, path, old, new, old_text):
        lang = 'py' if path.endswith('.py') else 'c'
        self.changed = {k for k, t in old.functions.items() if new.functions.get(k) != t}
        self.gained = set(new.functions) - set(old.functions)
        extra = additions(old.scope, new.scope)
        self.scope, self.added = extra is None, bool(extra)
        self.where = new.where

        def in_new_type(text, mark):
            m = re.match(r'(\w+)' + mark, text) if lang == 'c' else None
            return m and not re.search(r'\b%s\b' % m.group(1), old_text)
        self.reaches = any(
            not HARMLESS[lang].match(l) and not in_new_type(l, ': ') for l in extra or ()) or any(
            named_before(k[0], old_text) for k in self.gained
            if not is_case(k) and not in_new_type(k[0], '::'))

    def at(self, first, last):
        """The functions of the new version on its lines `first` to `last`."""
        return {k for a, b, k in self.where if a <= last and b >= first}


def named_before(name, old_text):
    last = re.split(r'::|\.', name)[-1].lstrip('~')
    return last.startswith('operator') or last in HOOKS or last.startswith('__') or bool(
        re.search(r'\b%s\b' % re.escape(last), old_text))


def delta(path, old_text, new_text):
    """The Delta from `old_text` to `new_text`, or None when either cannot be split."""
    old, new = split(path, old_text), split(path, new_text)
    if old is None or new is None:
        return None
    return Delta(path, old, new, old_text)
