"""The C++ sources that no preset builds, from the CMake files: a new file that nobody registered
passes every test, because nothing compiles it.

A source is built when a target of linux-gcc or windows-clang has it, or when a CMake file or a
script of a test names it: that is how the sources of another preset, those that must not compile
and those that a test compiles itself look. The word is enough, so a name in a comment hides an
unbuilt file."""
import os
import re
import subprocess

# Not part of any build: experiments, reports and programs run by hand, each with its own
# instructions.
APART = ('research/', 'bug-reports/', 'tools/audio-artifacts/')
WORD = re.compile(r'[A-Za-z0-9_-]+')


def tracked(root, *patterns):
    out = subprocess.run(['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard',
                          *patterns], cwd=root, capture_output=True, text=True, check=True)
    return [f for f in out.stdout.split('\0') if f]


def words(root):
    """Every word of the CMake files and of the scripts, but for the tools' tests."""
    found = set()
    for f in tracked(root, '*CMakeLists.txt', '*.cmake', '*.py'):
        if f.startswith('tools/tests/'):
            continue
        try:
            with open(os.path.join(root, f), encoding='utf-8', errors='replace') as text:
                found.update(WORD.findall(text.read()))
        except OSError:
            pass  # removed, and not staged yet
    return found


def unbuilt(root, files, presets):
    """Those of `files` (relative to `root`) that exist and that nothing builds. `presets`:
    cmake_tests.interpret of linux-gcc and of windows-clang."""
    sources = [f for f in files if f.endswith('.cpp') and not f.startswith(APART) and
               os.path.isfile(os.path.join(root, f))]
    if not sources:
        return []
    held = {os.path.relpath(s, root) for it in presets
            for table in (it.sources, it.library_sources)
            for of_target in table.values() for s in of_target}
    left = [f for f in sources if f not in held]
    named = words(root) if left else ()
    return sorted(f for f in left if os.path.basename(f)[:-len('.cpp')] not in named)
