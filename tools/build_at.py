"""`check.py build --at REV --out DIR TARGET...`: a past revision's binaries, built in a
temporary git worktree and copied to DIR; the caller's tree and its build/ stay as they are.

The worktree is `tree` in a directory of this tool's own under the system's temporary
directory (`vtr-build-at/<checkout>-<random>`), beside a file `owner` that says so and that
the run keeps locked. It is removed when the run ends, however it ends short of SIGKILL or a
power cut. What such a run leaves is removed by the next one: a directory of this name whose
`owner` names this checkout and which no process holds locked. Nothing else is removed.

`cached` is for tools that compare with a past revision again and again (`footprint.py
diff`): it keeps the files per revision, preset and target."""
import contextlib
import fcntl
import hashlib
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile

BASE = os.path.join(tempfile.gettempdir(), 'vtr-build-at')
OWNER = 'tools/build_at.py'
SUFFIXES = ('', '.elf', '.img', '.efi', '.exe', '.map')
TOOLCHAIN = ('g++-14', 'clang++-20', 'ld.lld-20')
KEPT = 3  # the revisions `cached` keeps


class Failed(Exception):
    """Why there are no binaries: (message, log or None, excerpt lines)."""

    def __init__(self, why, log=None, excerpt=()):
        super().__init__(why)
        self.why, self.log, self.excerpt = why, log, excerpt


def git(root, *args):
    return subprocess.run(['git', '-C', root] + list(args), capture_output=True, text=True)


def prefix(root):
    return hashlib.sha256(os.path.realpath(root).encode()).hexdigest()[:12] + '-'


def lock(path, root):
    """The open, locked `owner` file of the directory `path` when it is this checkout's and
    no running process holds it; None otherwise."""
    try:
        f = open(os.path.join(path, 'owner'), 'r+', encoding='utf-8')
    except OSError:
        return None
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if json.load(f) == {'made_by': OWNER, 'root': os.path.realpath(root)}:
            return f
    except (OSError, ValueError):
        pass
    f.close()
    return None


def remove(path, root):
    """Removes a directory of ours: its worktree from git's list, then its files."""
    git(root, 'worktree', 'remove', '--force', os.path.join(path, 'tree'))
    shutil.rmtree(path, ignore_errors=True)


def remove_leftovers(root, base=None):
    """Removes what killed runs of this checkout left; how many."""
    base, count = base or BASE, 0
    for name in sorted(os.listdir(base)) if os.path.isdir(base) else []:
        if name.startswith(prefix(root)):
            path = os.path.join(base, name)
            owner = lock(path, root)
            if owner:
                remove(path, root)
                owner.close()
                count += 1
    return count


def built_files(build_dir, target):
    """The files the build tree holds for TARGET: its program or image under each suffix,
    its library, or the device tree of an `<n>_dtb` target."""
    names = {target + s for s in SUFFIXES} | {'lib%s.a' % target}
    if target.endswith('_dtb'):
        names.add(target[:-len('_dtb')] + '.dtb')
    found = []
    for d, dirs, files in os.walk(build_dir):
        dirs[:] = [x for x in dirs if x != 'CMakeFiles']
        found += [os.path.join(d, f) for f in files if f in names]
    return found


def built_file(build_dir, target):
    """The file ninja builds for `target` in build_dir: the input of its phony edge
    (`ninja -t query`), or the target itself when it names a file."""
    p = subprocess.run(['ninja', '-C', build_dir, '-t', 'query', target], capture_output=True,
                       text=True)
    lines = p.stdout.splitlines()
    for k, line in enumerate(lines):
        if line.strip() == 'input: phony' and k + 1 < len(lines) and \
                lines[k + 1].startswith('    '):
            return os.path.join(build_dir, lines[k + 1].strip())
    return os.path.join(build_dir, target)


def presets(tree):
    with open(os.path.join(tree, 'CMakePresets.json'), encoding='utf-8') as f:
        return [p['name'] for p in json.load(f).get('configurePresets', [])
                if not p.get('hidden')]


def build(check, rev, preset, targets, out, root, base=None):
    """Builds TARGETS of PRESET at REV and copies their files to OUT: their paths there.
    `check` is check.py (its run and compiler_errors). Failed when it cannot. The logs go
    to OUT too."""
    found = build_each(check, rev, preset, targets, out, root, base)
    return sorted({f for files in found.values() for f in files})


def build_each(check, rev, preset, targets, out, root, base=None):
    """`build`, returning {target: its files in OUT}."""
    out = os.path.abspath(out)
    if os.path.realpath(out).startswith(os.path.join(os.path.realpath(root), 'build', '')):
        raise Failed('--out %s is in this tree\'s build/, which --at does not write to' % out)
    with worktree(rev, root, base) as (sha, tree):
        os.makedirs(out, exist_ok=True)
        return in_worktree(check, sha, preset, targets, out, tree)


@contextlib.contextmanager
def worktree(rev, root, base=None):
    """(the commit REV, the directory of a temporary worktree of it), removed at the end."""
    base = base or BASE
    sha = git(root, 'rev-parse', '--verify', '--quiet', rev + '^{commit}').stdout.strip()
    if not sha:
        raise Failed('--at: no commit %s' % rev)
    os.makedirs(base, exist_ok=True)
    left = remove_leftovers(root, base)
    if left:
        print('build --at: removed %d worktree(s) a killed run left' % left)

    def stop(*_):
        raise KeyboardInterrupt
    before = signal.signal(signal.SIGTERM, stop)
    path = tempfile.mkdtemp(prefix=prefix(root), dir=base)
    owner = None
    try:
        owner = open(os.path.join(path, 'owner'), 'w', encoding='utf-8')
        fcntl.flock(owner, fcntl.LOCK_EX)
        json.dump({'made_by': OWNER, 'root': os.path.realpath(root)}, owner)
        owner.flush()
        tree = os.path.join(path, 'tree')
        add = git(root, 'worktree', 'add', '--detach', tree, sha)
        if add.returncode != 0:
            raise Failed('git worktree add failed: ' + add.stderr.strip()[-300:])
        yield sha, tree
    finally:
        signal.signal(signal.SIGTERM, signal.SIG_IGN)  # removed whole, once begun
        remove(path, root)
        if owner:
            owner.close()
        signal.signal(signal.SIGTERM, before)


@contextlib.contextmanager
def patched(rev, patch, root, base=None):
    """`worktree`, with the file PATCH (what `git diff` prints) applied to it. Failed when it does
    not apply."""
    with worktree(rev, root, base) as (sha, tree):
        done = git(tree, 'apply', '--index', '--whitespace=nowarn', os.path.abspath(patch))
        if done.returncode != 0:
            raise Failed('%s does not apply to %s' % (patch, sha[:12]), None,
                         done.stderr.strip().splitlines()[:6])
        yield sha, tree


def program(rev, preset, target, out, root):
    """The path of the program TARGET at REV, built for another tool into OUT; exits when it
    cannot be."""
    done = subprocess.run([sys.executable, os.path.join(root, 'tools', 'check.py'), 'build',
                           '-p', preset, '--at', rev, '--out', out, target], stdout=sys.stderr)
    if done.returncode != 0:
        sys.exit('no %s of %s to compare with' % (target, rev))
    return os.path.join(out, target)


def in_worktree(check, sha, preset, targets, out, tree):
    have = presets(tree)
    if preset not in have:
        raise Failed('%s has no preset %s; its presets: %s' % (sha[:12], preset,
                                                               ', '.join(have)))
    build_dir = os.path.join(tree, 'build', preset)
    make = ['cmake', '--build', '--preset', preset]
    for t in targets:
        make += ['--target', t]
    for step, cmd in (('configure', ['cmake', '--preset', preset]), ('build', make)):
        log = os.path.join(out, '%s-%s.log' % (preset, step))
        # Contained: a build that is stopped must not go on writing in the removed worktree.
        status, text, _ = check.run(cmd, log, cwd=tree, contained=True)
        if status != 0:
            raise Failed('%s at %s failed (its sources may be too old for this machine\'s '
                         'tools, or lack the target)' % (step, sha[:12]), log,
                         check.compiler_errors(text) or text.strip().splitlines()[-3:])
    copied, found = {}, {}
    for t in targets:
        files = built_files(build_dir, t)
        if not files:  # an object library's object, or a path in the build tree
            files = [f for f in (built_file(build_dir, t),) if os.path.isfile(f)]
        if not files:
            raise Failed('%s built at %s, but no file of that name was found' % (t, sha[:12]))
        for f in files:
            to = os.path.join(out, os.path.basename(f))
            if copied.get(to, f) != f:
                raise Failed('two files are named %s: %s and %s' % (os.path.basename(f), f,
                                                                    copied[to]))
            copied[to] = f
        found[t] = sorted(os.path.join(out, os.path.basename(f)) for f in files)
    for to, f in copied.items():
        shutil.copy2(f, to)
    return found


def keep_log(failed, root, prefix):
    """Copies the log of a Failed, if it has one, to ROOT/build/logs/PREFIX<name>."""
    if failed.log:
        logs = os.path.join(root, 'build', 'logs')
        os.makedirs(logs, exist_ok=True)
        failed.log = shutil.copy(failed.log, os.path.join(
            logs, prefix + os.path.basename(failed.log)))


def toolchain():
    """Eight characters that change when a compiler or the linker is replaced."""
    text = ''
    for tool in TOOLCHAIN:
        path = os.path.realpath(shutil.which(tool) or tool)
        text += '%s %s\n' % (path, os.stat(path).st_mtime_ns if os.path.exists(path) else 0)
    return hashlib.sha256(text.encode()).hexdigest()[:8]


def cached(check, sha, preset, targets, root, base=None):
    """({target: the directory with its files built at the commit SHA}, the targets built now)
    out of build/bases/<sha>-<toolchain>/<preset>/, which keeps those of the KEPT revisions
    used last. What is missing is built in one worktree. Failed when it cannot be."""
    kept = os.path.join(root, 'build', 'bases')
    of_rev = os.path.join(kept, '%s-%s' % (sha[:12], toolchain()))
    dirs = {t: os.path.join(of_rev, preset, t.replace('/', '+')) for t in targets}
    missing = [t for t, d in dirs.items() if not os.path.isdir(d)]
    if missing:
        with tempfile.TemporaryDirectory(prefix='vtr-bases-') as out:
            try:
                found = build_each(check, sha, preset, missing, out, root, base)
            except Failed as e:
                keep_log(e, root, 'base-')  # it is in OUT, which goes
                raise
            for t in missing:
                os.makedirs(os.path.dirname(dirs[t]), exist_ok=True)
                part = tempfile.mkdtemp(prefix='.part-', dir=os.path.dirname(dirs[t]))
                for f in found[t]:
                    shutil.copy2(f, part)
                try:
                    os.rename(part, dirs[t])  # whole, or not there
                except OSError:  # another run made it meanwhile
                    shutil.rmtree(part)
    os.utime(of_rev)
    revs = sorted((e for e in os.scandir(kept) if e.is_dir()),
                  key=lambda e: e.stat().st_mtime_ns, reverse=True)
    for old in revs[KEPT:]:
        shutil.rmtree(old.path, ignore_errors=True)
    return dirs, missing
