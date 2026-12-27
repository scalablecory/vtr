"""`frames.py try TARGET --copy FILE[=HEADER] [-p PRESET] [REGEX]`: the coroutine frames that a
program has with a changed copy of a header, beside those that it has with the tree's.

The program is built as it is, and then its sources and those of its libraries that include the
header are compiled again as the preset compiles them, with the copy found first, and linked in
build/frames/. The tree and the preset's build stay as they are, so the change needs no undoing and
several can be tried one after another."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import shutil
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import linked  # noqa: E402  the commands of the program
from mutate import held  # noqa: E402
import processors  # noqa: E402


class Bad(Exception):
    """What was asked cannot be tried."""


def header_of(copy, root):
    """(the copy, the header of the tree that it stands for, as #include names it, its path) of
    FILE[=HEADER]. Without HEADER it is the only one of the file's name. The path is None for a
    HEADER that the tree does not have: a new one, by the name that #include has."""
    path, _, meant = copy.partition('=')
    if not os.path.isfile(path):
        raise Bad('no such file: %s' % path)
    listed = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'], cwd=root,
                            capture_output=True, text=True, check=True).stdout.split('\0')
    ends = '/' + (meant or os.path.basename(path)).lstrip('./')
    found = sorted({f for f in listed if '/include/' in f and ('/' + f).endswith(ends)})
    if meant and not found:
        return os.path.abspath(path), ends[1:], None
    if not found:
        raise Bad('the tree has no headers %s: for a new one, say the name that #include has, '
                  '--copy %s=vtr/x/%s' % (ends[1:], path, ends[1:]))
    if len(found) != 1:
        raise Bad('the tree has %d headers %s: say which with --copy %s=HEADER%s' % (
            len(found), ends[1:], path, ''.join('\n    ' + f for f in found[:12])))
    return os.path.abspath(path), found[0].split('/include/', 1)[1], os.path.join(root, found[0])


def run(command, where, what):
    p = subprocess.run(command, cwd=where, capture_output=True, text=True)
    if p.returncode:
        errors = [l for l in p.stderr.splitlines() if 'error' in l or 'undefined' in l]
        raise Bad('%s does not %s:\n    %s' % (*what, '\n    '.join(
            l.replace(ROOT + '/', '') for l in (errors or p.stderr.splitlines()[-10:])[:10])))


def make(program, copies, out, jobs):
    """Links the program with `copies`, header_of's answers, in the folder `out`: its path, and how
    many sources were compiled again."""
    shutil.rmtree(out, ignore_errors=True)
    over = os.path.join(out, 'include')
    todo, unread = {}, {}
    for copy, name, header in copies:
        there = os.path.join(over, name)
        os.makedirs(os.path.dirname(there), exist_ok=True)
        shutil.copyfile(copy, there)
        if not header:
            unread[there] = name
            continue
        with_it = program.with_file(header)
        if not with_it:
            raise Bad('%s is not built from %s' % (program.target, name))
        for o in with_it:
            todo.setdefault(o, []).append(there)

    def again(item):
        i, (old, used) = item
        unit, new = program.units[old], os.path.join(out, '%d.o' % i)
        first, *rest = program.compile(unit)
        run([first, '-I' + over, *rest, '-Wno-error', '-MD', '-MF', new + '.d', '-c', unit['file'],
             '-o', new], unit['directory'], (os.path.basename(unit['file']), 'compile with it'))
        with open(new + '.d', encoding='utf-8') as f:
            read = f.read()
        for there in used:  # one beside its includer, or found by another path, is the tree's
            if there not in read:
                raise Bad('%s still reads the tree\'s %s' % (
                    unit['file'], os.path.relpath(there, over)))
        for there in [t for t in unread if t in read]:
            unread.pop(there, None)
        return old, new
    with ThreadPoolExecutor(jobs) as pool:
        new = dict(pool.map(again, enumerate(todo.items())))
    if unread:  # a wrong name, or nobody includes it: the program would be the tree's
        raise Bad('the tree has no headers %s, and nothing that is compiled with the copies reads '
                  'one: a copy of a header includes it by this name' % ', '.join(unread.values()))
    exe = os.path.join(out, program.target)
    words = program.link(exe, {o: n for o, n in new.items() if o in program.objects})
    # Before the libraries: what one has under the same names is then not taken from it.
    at = max(i for i, w in enumerate(words) if w.endswith(('.o', '.obj'))) + 1
    words[at:at] = [n for o, n in new.items() if o not in program.objects]
    run(words, program.dir, (program.target, 'link with it'))
    return exe, len(new)


def main(argv, frames_of, diff):
    """`frames_of(binary, regex)`: {coroutine: its largest frame}; `diff`: frames.diff."""
    ap = argparse.ArgumentParser(prog='frames.py try', description=__doc__)
    ap.add_argument('target')
    ap.add_argument('regex', nargs='?')
    ap.add_argument('--copy', action='append', required=True, metavar='FILE[=HEADER]')
    ap.add_argument('-p', '--preset', default='linux-clang')
    a = ap.parse_intermixed_args(argv)
    why = held.refusal(ROOT)  # it would build a mutant
    if why:
        print(why)
        return 2
    import check
    try:
        copies = [header_of(c, ROOT) for c in a.copy]
        if not check.build(a.preset, [a.target]):
            return 1
        program = linked.Program(os.path.join(ROOT, 'build', a.preset), a.target)
        exe, count = make(program, copies, os.path.join(
            ROOT, 'build', 'frames', '%s-%s' % (a.preset, a.target)), processors.build_jobs())
    except (Bad, linked.Unknown) as why:
        print('[FAIL] frames try: %s' % why)
        return 1
    print('[ok] %s on %s with %s, %d source(s) compiled again -> %s' % (
        a.target, a.preset, ', '.join(name for _, name, _ in copies), count,
        os.path.relpath(exe, ROOT)))
    before = frames_of(os.path.join(program.dir, program.output), a.regex)
    after = frames_of(exe, a.regex)
    if not before and not after:
        print('[FAIL] frames try: no coroutine frame%s in it' % (
            ' matches %s' % a.regex if a.regex else ''))
        return 1
    for line in diff(before, after):
        print(line)
    for word, found in (('in the tree', before), ('with the copy', after)):
        if found:
            name = max(found, key=lambda n: found[n]['size'])
            print('largest %s: %d  %s' % (word, found[name]['size'], name))
    return 0
