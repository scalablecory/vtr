"""Whether a branch that changes a component's public headers looked at its usage guide
(plan/rules.md, "Usage stays the best showcase"); check_release.py runs it.

The branch is the working tree against the merge base with main (tools/merge_base.py), so
what a rebase or a merge brought in from main is not its change, and on main itself nothing
is. For a component that has a USAGE.md, a change to a public header (include/ but not a
detail/ directory; comments and white space do not count) needs a change to USAGE.md or to
examples/, or a line that the branch adds to the CHANGELOG:

    Usage guide unchanged: <why>

A guide the branch removes is a finding too, unless the component went with it."""
import pathlib
import re
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import merge_base  # noqa: E402
from mutate.units import strip_comments  # noqa: E402

UNCHANGED = re.compile(r'^\+[\s*-]*Usage guide unchanged: \S')


def git(root, *args):
    """What git prints; RuntimeError when it fails."""
    p = subprocess.run(['git', *args], cwd=root, capture_output=True, text=True,
                       errors='replace')
    if p.returncode != 0:
        raise RuntimeError('git %s: %s' % (args[0], p.stderr.strip()))
    return p.stdout


def code(text):
    """A header's text without what no caller sees: comments and white space."""
    return ''.join(strip_comments(text).split())


class Branch:
    """What this tree changed since it left main. `base` is None when there is no main to
    compare with."""

    def __init__(self, root):
        self.root = pathlib.Path(root)
        self.base, _ = merge_base.with_main(str(root))
        if self.base is None:
            return
        diff = git(root, 'diff', '--name-only', '--no-renames', '-z', self.base, '--')
        new = git(root, 'ls-files', '--others', '--exclude-standard', '-z')
        self.changed = {f for f in (diff + new).split('\0') if f}

    def before(self, path):
        """The file's text where the branch left main, '' when it was not there."""
        p = subprocess.run(['git', 'show', '%s:%s' % (self.base, path)], cwd=self.root,
                           capture_output=True, text=True, errors='replace')
        return p.stdout if p.returncode == 0 else ''

    def now(self, path):
        f = self.root / path
        return f.read_text(encoding='utf-8', errors='replace') if f.is_file() else ''

    def headers(self, d):
        """The public headers under the component directory d whose code changed."""
        own = (f for f in sorted(self.changed) if f.startswith(d + '/include/'))
        return [f for f in own if '/detail/' not in f and
                code(self.before(f)) != code(self.now(f))]

    def says_why(self, d):
        """Whether the branch adds the CHANGELOG line that leaves the guide as it is."""
        log = d + '/CHANGELOG.md'
        diff = git(self.root, 'diff', '-U0', self.base, '--', log)
        return any(UNCHANGED.match(line) for line in diff.splitlines())

    def problems(self, d):
        """The findings for the component at d (from the root)."""
        guide = d + '/USAGE.md'
        if not (self.root / guide).is_file():
            gone = guide in self.changed and self.before(guide)
            return ['this branch removes USAGE.md'] if gone else []
        if guide in self.changed or any(f.startswith(d + '/examples/') for f in self.changed):
            return []
        headers = self.headers(d)
        if not headers or self.says_why(d):
            return []
        return ['this branch changes %s%s and leaves USAGE.md and examples/ as they were: '
                'update them, or add "Usage guide unchanged: <why>" to the CHANGELOG'
                % (headers[0][len(d) + 1:],
                   ' and %d more' % (len(headers) - 1) if headers[1:] else '')]
