"""How `probe.py` compiles and links a scratch source: the ways (a compiler, a preset or a program
of one, each with the flags given), the headers (the tree's, a revision's, or those of a folder
before the tree's), and the libraries that a program needs, found from the headers it reads.

A preset's build tree is written by `check.py build` alone, which brings the libraries up to date
before they are linked."""
import glob
import json
import os
import re
import shlex
import shutil
import subprocess
import tempfile

import build_at
import linked

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
COMPILERS = {'gcc': '/usr/bin/g++-14', 'clang': '/usr/bin/clang++-20'}
LIBRARIES_OF = {'gcc': 'linux-gcc', 'clang': 'linux-clang'}  # whose, for a compiler's program
NM = '/usr/bin/llvm-nm-20'  # it reads every preset's objects
CXXFILT = '/usr/bin/llvm-cxxfilt-20'
WINDOWS = 'windows-clang'
KEPT = 3  # the revisions whose headers stay in build/probe/at/
STATIC = re.compile(r'^build (\S+\.(?:a|lib)): CXX_STATIC_LIBRARY_LINKER\S*(.*)$', re.M)
SYSTEM = re.compile(r'(?<= )-l\w+\.lib\b')  # Windows' own libraries, on a link's line
COMPONENT = re.compile(r'(?:libraries/[^/]+|hal(?:/[^/]+)??|tools|platforms)/([^/]+)/include/')
MISSING = re.compile(r"undefined (?:reference to|symbol:) [`']?([^\s'`]+)")
GUARD = 'hal/windows/iocp/tests/iocp_loopback_only.cpp'  # no listening beyond this computer


class Stop(Exception):
    """What was asked cannot be done, and what to do."""


class Failed(Exception):
    """A compile or a link that failed: its output, and WHAT in words."""
    what = 'does not link'


def git(*args):
    return subprocess.run(['git', *args], cwd=ROOT, capture_output=True, text=True).stdout


def extracted(sha):
    """The folder with the headers of the commit SHA at their paths."""
    at = os.path.join(ROOT, 'build', 'probe', 'at')
    there = os.path.join(at, sha[:12])
    if not os.path.isdir(there):
        os.makedirs(at, exist_ok=True)
        of_rev = [f for f in git('ls-tree', '-r', '--name-only', '-z', sha).split('\0')
                  if f.endswith(('.hpp', '.h', '.inc')) or '/include/' in f or
                  '/freestanding/' in f]
        with tempfile.TemporaryDirectory(dir=at, prefix='.part-') as part:
            tree = os.path.join(part, 'tree')
            os.mkdir(tree)
            with subprocess.Popen(['git', '--literal-pathspecs', 'archive', sha, '--', *of_rev],
                                  cwd=ROOT, stdout=subprocess.PIPE) as p:
                done = subprocess.run(['tar', 'x', '-C', tree], stdin=p.stdout, check=False)
            if p.returncode or done.returncode:
                raise Stop('the headers of %s cannot be read' % sha[:12])
            os.rename(tree, there)
    os.utime(there)
    kept = sorted((e for e in os.scandir(at) if e.is_dir()), key=lambda e: e.stat().st_mtime_ns)
    for old in kept[:-KEPT]:
        shutil.rmtree(old.path, ignore_errors=True)
    return there


class Headers:
    """The tree's; those of the revision NAME; or those of the folder NAME before the tree's."""

    def __init__(self, name=None):
        self.name, self.root, self.folder, self.sha = name, ROOT, None, None
        if name is not None and os.path.isdir(name):
            self.folder = os.path.abspath(name)
        elif name is not None:
            self.sha = git('rev-parse', '--verify', '--quiet', name + '^{commit}').strip()
            if not self.sha:
                raise Stop('%s is no file, no folder of headers and no revision' % name)
            self.root = extracted(self.sha)

    def words(self, command):
        """COMMAND, a compiler and its options, with these headers."""
        if self.folder:
            return [command[0], '-I' + self.folder, *command[1:]]
        here = re.compile(r'(-I|-isystem|)%s/(?!build/)' % re.escape(ROOT))
        return [here.sub(lambda m: m.group(1) + self.root + '/', w) if here.match(w) else w
                for w in command]

    def taken(self, read):
        """The names, as #include has them, of the folder's headers among READ."""
        names = [os.path.relpath(p, self.folder) for p in read if p.startswith(self.folder + '/')]
        return [n for n in names if 'include/' not in n]  # a folder of the tree holds those

    def check(self, source, read):
        """Refuses an answer that is not about these headers; READ is what the compiler read."""
        if self.folder and not self.taken(p for p in read if p != source):
            raise Stop('%s reads no header of %s: a file lies there as #include names it, '
                       'vtr/raster/line.hpp' % (source, self.name))
        if self.sha:
            own = os.path.dirname(source)  # what lies beside the program stays as it is
            for p in read:
                if p.startswith(ROOT + '/') and not p.startswith(ROOT + '/build/') and \
                        os.path.dirname(p) != own:
                    raise Stop('%s reads the tree\'s %s, and not that of %s' % (
                        source, p[len(ROOT) + 1:], self.name))


def include_dirs(preset=None):
    """The include directories of the libraries, of the tools and of hal/, there without those of
    another system than the preset's (both have a vtr/net/system_network.hpp)."""
    system = 'windows' if preset == WINDOWS else \
        'linux' if preset is None or preset.startswith('linux-') else None
    found = [d for pattern in ('libraries/*/*', 'hal/*', 'hal/*/*', 'tools/testing', 'tools/bench')
             for d in sorted(glob.glob(os.path.join(ROOT, *pattern.split('/'), 'include')))]
    others = tuple(os.path.join(ROOT, 'hal', s, '') for s in ('linux', 'windows') if s != system)
    return [d for d in found if not d.startswith(others)]


def include_of(path, preset):
    """What #include names the header PATH by: as a program does when it is a public one, so that
    a revision's or a folder's takes its place."""
    name = path.rpartition('/include/')[2]
    if any(os.path.join(d, name) == path for d in include_dirs(preset)):
        return '<%s>' % name
    return '"%s"' % path


class Way:
    """One way to compile: its NAME, the COMMAND without a source, the preset whose libraries a
    program of it links, the directory it runs in and, for --like, the program."""

    def __init__(self, name, command, preset, directory=None, program=None):
        self.name, self.command, self.preset = name, command, preset
        self.directory, self.program = directory or ROOT, program

    def compile(self, source, obj, headers, *more):
        """Compiles SOURCE to OBJ; the files that it read. A scratch source may have warnings that
        the tree refuses."""
        there = os.path.abspath(source)
        try:
            run([*headers.words(self.command), '-Wno-error', *more, '-MD', '-MF', obj + '.d', '-c',
                 there, '-o', obj], self.directory)
        except Failed as why:
            why.what = 'does not compile (%s)%s' % (
                self.name, ' with the headers of %s' % headers.name if headers.name else '')
            raise
        with open(obj + '.d', encoding='utf-8') as f:
            words = f.read().replace('\\\n', ' ').partition(': ')[2].split()
        read = [os.path.normpath(os.path.join(self.directory, w)) for w in words]
        headers.check(there, read)
        return read


def run(command, directory):
    p = subprocess.run(command, cwd=directory, capture_output=True, text=True, check=False)
    if p.returncode:
        raise Failed(p.stderr or p.stdout)


def ways(presets, compilers, like, flags, source):
    """The ways that the options ask for. FLAGS: one string of options for each variant."""
    out = []
    for name in presets or compilers:
        for more in flags or ['']:
            words, called = shlex.split(more), name + (' ' + more if len(flags) > 1 else '')
            if not presets:
                out.append(Way(called, [
                    COMPILERS[name], '-std=c++23', '-O2', '-g', '-ffp-contract=off', '-Wall',
                    *words, *['-I' + d for d in include_dirs()]], LIBRARIES_OF[name]))
                continue
            configured(name)
            build = os.path.join(ROOT, 'build', name)
            if like:
                program = linked.Program(build, like)
                unit = program.sources[0]
                out.append(Way(called, [*program.compile(unit), *words], name, unit['directory'],
                               program))
                continue
            with open(os.path.join(build, 'compile_commands.json'), encoding='utf-8') as f:
                unit = unit_of(json.load(f), source)
            out.append(Way(called, [*without_source(unit), *words, *[
                '-I' + d for d in include_dirs(name)]], name, unit['directory']))
    return out


def configured(preset):
    import check
    if not check.ensure_configured(preset):
        raise Stop('%s is not configured' % preset)


def unit_of(units, source):
    """What a preset compiles SOURCE by: its own command when it is one of the preset's sources,
    and otherwise that of a library's test."""
    source = os.path.abspath(source)
    cxx = [u for u in units if u['file'].endswith('.cpp')]
    return min(cxx, key=lambda u: (
        os.path.normpath(os.path.join(u['directory'], u['file'])) != source,
        '/libraries/' not in u['file'], '/tests/' not in u['file'], u['file']))


def without_source(unit):
    """The unit's command without its source and what it writes."""
    from mutate import compile as compiling
    words = compiling.syntax_command(unit)
    out = words.index('-o')
    del words[out:out + 2]
    here = os.path.normpath(os.path.join(unit['directory'], unit['file']))
    return [w for w in words if w != '-c' and
            os.path.normpath(os.path.join(unit['directory'], w)) != here]


def component_of(path):
    """The component whose public header PATH is, or None."""
    m = COMPONENT.search(path)
    return m and m.group(1)


class Libraries:
    """The static libraries that a preset builds, from its build.ninja."""

    def __init__(self, preset):
        self.preset, self.dir = preset, os.path.join(ROOT, 'build', preset)
        with open(os.path.join(self.dir, 'build.ninja'), encoding='utf-8') as f:
            text = f.read()
        self.made_of, self.below = {}, {}
        for lib, inputs in STATIC.findall(text):
            objects, _, order = inputs.partition(' || ')
            self.made_of[lib] = objects.partition(' | ')[0].split()
            self.below[lib] = [w for w in order.split() if w.endswith(('.a', '.lib'))]
        self.system = sorted(set(SYSTEM.findall(text)) - {'-ldelayimp.lib'})

    def of(self, component):
        """Those of a component, without the ones that bring a main()."""
        return [lib for lib in self.made_of if lib.split('/')[-2:-1] == [component] and
                not re.search(r'_main\.|fuzz_replay\.', lib)]

    def closure(self, first):
        """FIRST and all that they need."""
        out, todo = [], list(first)
        while todo:
            lib = todo.pop(0)
            if lib not in out:
                out.append(lib)
                todo += self.below.get(lib, ())
        return out

    def defined(self, libs):
        """{macro: value} that each object of one of LIBS was compiled with. A program that has
        others can have another layout of the same class. NDEBUG is not among them: no header of
        the tree reads it, and it would take the asserts out of a scratch source."""
        with open(os.path.join(self.dir, 'compile_commands.json'), encoding='utf-8') as f:
            units = {os.path.relpath(os.path.join(u['directory'], u['output']), self.dir): u
                     for u in json.load(f) if u.get('output')}
        out, whose = {}, {}
        for lib in libs:
            each = [definitions(shlex.split(units[o]['command'])).items()
                    for o in self.made_of[lib] if o in units]
            for name, value in sorted(set.intersection(*map(set, each)) if each else ()):
                if out.setdefault(name, value) != value:
                    raise Stop('%s has %s=%s and %s has %s=%s: no one program links both' % (
                        whose[name], name, out[name], lib, name, value))
                whose.setdefault(name, lib)
        out.pop('NDEBUG', None)
        return out

    def reading(self, libs, header):
        """Those of LIBS with an object that the compiler read HEADER for."""
        out = []
        for lib in libs:
            deps = linked.ninja(self.dir, 'deps', *self.made_of[lib])
            if any(os.path.realpath(os.path.join(self.dir, line.strip())) == header
                   for line in deps.splitlines() if line.startswith(' ')):
                out.append(lib.split('/')[-2])
        return out

    def files(self, libs, headers):
        """The paths of LIBS as the tree is now, or as the revision of HEADERS had them."""
        import check
        targets = [target_of(lib) for lib in libs]
        if not targets:  # to build nothing by name is to build the whole tree
            return []
        if headers.sha:
            try:
                dirs, _ = build_at.cached(check, headers.sha, self.preset, targets, ROOT)
            except build_at.Failed as e:
                raise Stop('the libraries of %s: %s%s' % (headers.name, e.why, ''.join(
                    '\n    ' + line for line in e.excerpt))) from e
            return [glob.glob(os.path.join(dirs[t], '*'))[0] for t in targets]
        if not check.build(self.preset, targets):
            raise Stop('without its libraries nothing is linked')
        return [os.path.join(self.dir, lib) for lib in libs]

    def holding(self, symbols):
        """{symbol: the components with a library, of those built, that defines it}."""
        built = [lib for lib in self.made_of if os.path.isfile(os.path.join(self.dir, lib))]
        found = {s: set() for s in symbols}
        for lib in built:
            for line in subprocess.run([NM, '--defined-only', '--no-sort', '--quiet', lib],
                                       cwd=self.dir, capture_output=True, text=True,
                                       check=False).stdout.splitlines():
                name = line.rpartition(' ')[2]
                if name in found:
                    found[name].add(lib.split('/')[-2])
        return found, len(built)


def definitions(command):
    """{macro: value} of a compiler's COMMAND; no value for one that it takes away (-U)."""
    out = {}
    for word, after in zip(command, [*command[1:], '']):
        if word[:2] in ('-D', '-U'):
            name, given, value = (word[2:] or after).partition('=')
            out[name] = None if word[1] == 'U' else value if given else '1'
    return out


def target_of(lib):
    return re.sub(r'^lib|\.\w+$', '', os.path.basename(lib))


def links(preset):
    """Whether a source alone makes a program of the preset: an image needs its board."""
    return preset == WINDOWS or preset.startswith('linux-')


def runs_here(preset):
    """Whether this machine runs a program of the preset by itself."""
    return links(preset) and preset != 'linux-aarch64'


def without(way, wanted):
    """The options that WAY needs to have the macros WANTED, {macro: value}; refuses when it has
    one with another value."""
    has = definitions(way.command)
    for name, value in wanted.items():
        if has.get(name, value) != value:
            raise Stop('its libraries were compiled with -D%s=%s, and it is compiled with %s: two '
                       'layouts of one class in one program' % (
                           name, value, '-U' + name if has[name] is None else
                           '-D%s=%s' % (name, has[name])))
    return ['-D%s=%s' % (n, v) for n, v in wanted.items() if n not in has]


def program(way, source, exe, headers, more):
    """Makes the program EXE of SOURCE; (the components whose libraries it links, those of MORE
    among them, the options that it was compiled with because these were)."""
    obj = exe + '.o'
    for old in (exe, obj):  # what fails leaves no program of an earlier time
        if os.path.exists(old):
            os.remove(old)
    if way.program:  # its libraries, other sources and generated headers
        import check
        if not check.build(way.preset, [way.program.target]):
            raise Stop('%s is not built, so nothing is linked like it' % way.program.target)
    read = way.compile(source, obj, headers)
    if way.program:
        like(way, obj, exe, headers, read, more)
        return [], []
    if way.preset == WINDOWS:
        way = Way(way.name, [*way.command, '-fuse-ld=lld'], way.preset, way.directory)
    if not more:  # most need no library, and then no preset either
        try:
            run([*way.command, obj, '-o', exe], way.directory)
            return [], []
        except Failed:
            pass
    configured(way.preset)
    libraries, added = Libraries(way.preset), []
    while True:
        first = [lib for c in dict.fromkeys(map(component_of, read)) if c
                 for lib in libraries.of(c)]
        first += named(libraries, more)
        if any(component_of(p) == 'testing' for p in read) and not has_main(obj):
            first.append(next(lib for lib in libraries.made_of if '_testing_main.' in lib))
        libs = libraries.closure(first)
        lacking = without(way, libraries.defined(libs))
        if not lacking:
            break
        added += lacking  # with them it can read more headers, and so need more libraries
        way = Way(way.name, [*way.command, *lacking], way.preset, way.directory)
        read = way.compile(source, obj, headers)
    unchanged(way.preset, headers, read, lambda h: libraries.reading(libs, h))
    paths = libraries.files(libs, headers)
    if way.preset == WINDOWS:
        paths += libraries.system
        if any('/vtr_iocp.' in lib for lib in libs):
            guard = exe + '.guard.o'
            way.compile(os.path.join(ROOT, GUARD), guard, Headers())
            paths.insert(0, guard)
    link(way, [*way.command, obj, *grouped(way, paths), '-o', exe], libraries, way.directory)
    return list(dict.fromkeys(lib.split('/')[-2] for lib in libs)), added


def grouped(way, paths):
    """PATHS in an order that does not matter to the linker."""
    return paths if way.preset == WINDOWS else ['-Wl,--start-group', *paths, '-Wl,--end-group']


def named(libraries, components):
    import check
    out = []
    for c in components:
        if check.component_dir(c, ROOT) is None:
            raise Stop('--link %s: no component of that name (tools/check.py list WORD)' % c)
        out += libraries.of(c)  # none when it has headers alone
    return out


def has_main(obj):
    out = subprocess.run([NM, '--defined-only', obj], capture_output=True, text=True,
                         check=True).stdout
    return any(line.split()[-1] == 'main' for line in out.splitlines() if line.split())


def unchanged(preset, headers, read, reading):
    """Refuses a header of a folder that something else to be linked was compiled with: the two
    would each have another idea of it. `reading(header)` names what was."""
    if not headers.folder:
        return
    for name in headers.taken(read):
        for there in [os.path.realpath(os.path.join(d, name)) for d in include_dirs(preset)]:
            others = reading(there) if os.path.isfile(there) else []
            if others:
                raise Stop('it would link %s, compiled with the tree\'s %s. Compare whole '
                           'programs (frames.py try --copy, insn.py --base-headers), or ask what '
                           'needs no link (--sizeof, --functions)' % (
                               ', '.join(others[:5]), name))


def like(way, obj, exe, headers, read, more):
    """The program of --like with OBJ in place of its first source."""
    if headers.sha:
        raise Stop('the other sources and the libraries of %s are the tree\'s: for a whole program '
                   'of %s, tools/check.py build -p %s --at %s --out DIR %s' % (
                       way.program.target, headers.name, way.preset, headers.name,
                       way.program.target))
    libraries = Libraries(way.preset)
    has = [lib for lib in libraries.made_of if lib in way.program.words]
    unchanged(way.preset, headers, read, lambda h: [
        o for o in way.program.with_file(h) if o != way.program.objects[0]])
    others = [lib for lib in libraries.closure(named(libraries, more)) if lib not in has]
    command = way.program.link(exe, {way.program.objects[0]: obj})
    link(way, [*command, *libraries.files(others, headers)], libraries, way.program.dir)


def link(way, command, libraries, directory):
    """Runs a link; when names stay undefined, says which libraries have them."""
    try:
        run([*command, '-Wl,/demangle:no' if way.preset == WINDOWS else '-Wl,--no-demangle'],
            directory)
        return
    except Failed as why:
        names = list(dict.fromkeys(MISSING.findall(str(why))))
        if not names:
            raise
    found, built = libraries.holding(names)
    lines, needed = [], []
    for symbol, shown in zip(names, demangled(names)):
        where = sorted(found[symbol])
        lines.append('%s: %s' % (shown, 'in ' + ' or '.join(where) if where else 'in no library'))
        needed += [where[0]] if len(where) == 1 else []
    text = 'undefined:\n    ' + '\n    '.join(lines[:15])
    if 'main' in names:
        text += '\nit has no main(): --functions compiles it alone'
    if needed:
        text += '\ngive --link %s' % ','.join(dict.fromkeys(needed))
    if any(not found[n] for n in names if n != 'main'):
        text += '\n%d of the %d libraries of %s are built and were looked at; a function of an ' \
            'executable\'s own source comes with --like TARGET' % (
                built, len(libraries.made_of), libraries.preset)
    raise Stop(text)


def demangled(names):
    return subprocess.run([CXXFILT, *names], capture_output=True, text=True,
                          check=True).stdout.splitlines() if names else []
