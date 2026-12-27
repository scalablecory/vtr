"""Whether a build folder holds the cache variables that its CMake preset gives.

CMake reads a preset only in `cmake --preset NAME`. When ninja runs CMake again, because a CMake
file changed, the cache keeps its values, so a variable that a preset gained, changed or lost
since never reaches a folder that exists: VTR_ASYNC_FRAMES stayed OFF in three checkouts whose
preset said ON, and their tests passed (2026-12-27). tools/check.py asks here before it builds
(ensure_configured) and configures again where the answer is not empty.

`asked` reads the presets as CMake does: files that they include, CMakeUserPresets.json,
inheritance (the preset's own value first, then its parents in their order), `null`, typed values
and the macros. A value with a macro of the environment ($env{X}, $penv{X}) or an unknown one is
left out, by name: only CMake can say what it is.

After a configure, `remember` writes build/PRESET/.vtr-preset.json: what the preset asked, and
where the cache says something else all the same (a CMake file sets the variable itself). So a
comparison that never becomes equal costs one configure, not one a call, and a variable that the
preset no longer gives is known and taken out. A value that somebody set by hand is left alone
while the preset does not name its variable."""
import contextlib
import json
import os
import platform
import re

try:
    import fcntl
except ImportError:  # Windows
    fcntl = None

STAMP = '.vtr-preset.json'
TOOLCHAIN = 'CMAKE_TOOLCHAIN_FILE'
_MACRO = re.compile(r'\$(\w*)\{([^}]*)\}')
_ENTRY = re.compile(r'(?:"([^"]*)"|([^:=]*)):[A-Z]+=(.*)')


def _load(path, found, seen):
    """Adds {name: (preset, its file's directory)} of a presets file and those it includes."""
    path = os.path.realpath(path)
    if path in seen:
        return
    seen.add(path)
    with open(path, encoding='utf-8') as f:
        data = json.load(f)
    for name in data.get('include', []):
        _load(os.path.join(os.path.dirname(path), name), found, seen)
    for p in data.get('configurePresets', []):
        found[p['name']] = (p, os.path.dirname(path))


def presets(root):
    """{name: (configure preset, its file's directory)} of the checkout, hidden ones too."""
    found, seen = {}, set()
    for name in ('CMakePresets.json', 'CMakeUserPresets.json'):
        path = os.path.join(root, name)
        if os.path.exists(path):
            _load(path, found, seen)
    return found


def _values(found, name):
    """({variable: its value or None}, generator) of a preset with what it inherits."""
    preset = found[name][0]
    own = {k: v['value'] if isinstance(v, dict) else v
           for k, v in preset.get('cacheVariables', {}).items()}
    if 'toolchainFile' in preset:
        own[TOOLCHAIN] = preset['toolchainFile']
    values = {k: ('TRUE' if v else 'FALSE') if isinstance(v, bool) else v
              for k, v in own.items()}
    generator, parents = preset.get('generator'), preset.get('inherits', [])
    for parent in [parents] if isinstance(parents, str) else parents:
        theirs, their_generator = _values(found, parent)
        values = {**theirs, **values}
        generator = generator or their_generator
    return values, generator


def asked(root, name):
    """({variable: value}, [names left out]) that the preset gives the cache."""
    found = presets(root)
    values, generator = _values(found, name)
    root = os.path.abspath(root)
    known = {'fileDir': found[name][1],  # of the file of NAME, also in what it inherits
'sourceDir': root, 'sourceParentDir': os.path.dirname(root),
             'sourceDirName': os.path.basename(root), 'presetName': name,
             'generator': generator or '', 'hostSystemName': platform.system(),
             'dollar': '$', 'pathListSep': os.pathsep}
    given, left_out = {}, []
    for variable, value in values.items():
        if value is None:
            continue
        if any(kind or macro not in known for kind, macro in _MACRO.findall(value)):
            left_out.append(variable)
        else:
            given[variable] = _MACRO.sub(lambda m: known[m.group(2)], value)
    return given, left_out


def cache(build_dir):
    """{variable: value} of a build folder's CMakeCache.txt."""
    found = {}
    with open(os.path.join(build_dir, 'CMakeCache.txt'), encoding='utf-8',
              errors='replace') as f:
        for line in f:
            m = None if line.startswith(('#', '//')) else _ENTRY.match(line)
            if m:
                value = m.group(3)
                if len(value) > 1 and value[0] == value[-1] == "'":  # it ends in a space
                    value = value[1:-1]
                found[m.group(1) or m.group(2)] = value
    return found


def _stamp(build_dir):
    try:
        with open(os.path.join(build_dir, STAMP), encoding='utf-8') as f:
            said = json.load(f)
        return said['asked'], said['kept']
    except (OSError, ValueError, KeyError, TypeError):
        return {}, {}


def differing(root, name):
    """[(variable, its value in build/NAME's cache or None, what the preset gives or None)]
    where a configure would change something; empty where the presets cannot be read, which
    CMake then says itself."""
    build_dir = os.path.join(root, 'build', name)
    try:
        now, has = asked(root, name)[0], cache(build_dir)
    except (OSError, ValueError, KeyError, TypeError, AttributeError, RecursionError):
        return []
    before, kept = _stamp(build_dir)
    found = [(v, has.get(v), value) for v, value in now.items() if has.get(v) != value
             and not (before.get(v) == value and v in kept and kept[v] == has.get(v))]
    # The preset gave it and no longer does; what somebody has set since is theirs.
    return found + [(v, value, None) for v, value in before.items()
                    if v not in now and has.get(v) == value]


def remember(root, name):
    """Records what build/NAME was configured with; [(variable, the cache's value or None, the
    preset's)] of what a CMake file set otherwise."""
    build_dir = os.path.join(root, 'build', name)
    try:
        now, has = asked(root, name)[0], cache(build_dir)
        kept = {v: has.get(v) for v, value in now.items() if has.get(v) != value}
        if _stamp(build_dir) != (now, kept):
            path = os.path.join(build_dir, STAMP)
            part = '%s.%d' % (path, os.getpid())
            with open(part, 'w', encoding='utf-8') as f:
                json.dump({'asked': now, 'kept': kept}, f, indent=1)
            os.replace(part, path)
    except (OSError, ValueError, KeyError, TypeError, AttributeError, RecursionError):
        return []
    return [(v, value, now[v]) for v, value in kept.items()]


def told(differences):
    """'A=1 where the preset says 2; no B where it says 3; C=4, which it no longer gives'."""
    words = []
    for variable, has, wants in differences:
        held = 'no ' + variable if has is None else '%s=%s' % (variable, has)
        words.append(held + (', which the preset no longer gives' if wants is None
                             else ' where the preset says %s' % (wants or 'nothing')))
    return '; '.join(words)


@contextlib.contextmanager
def lock(path):
    """One process at a time, until the block ends or the process does."""
    with open(path, 'a', encoding='utf-8') as f:
        if fcntl:
            fcntl.flock(f, fcntl.LOCK_EX)
        yield
