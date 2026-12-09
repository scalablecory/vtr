#!/usr/bin/env python3
"""PreToolUse hook for Bash: refuse shell commands that write or patch repository sources.

CLAUDE.md, "Files through the file tools": sources are changed with Edit and Write, so
every change shows as a diff and is checkpointed. This hook enforces it. It reads the hook
JSON on stdin and exits 2 (which blocks the call and returns stderr to the agent) when the
command would edit a file inside a vtr checkout (the main one or a worktree), outside
that checkout's build/, by:

  - sed -i or perl -pi
  - a redirect (>, >>) or tee into a source or document file
  - inline Python (python3 - or -c) that writes a file under a source directory

Targets are resolved against the command's working directory (the hook's `cwd`, then any
`cd DIR` earlier in the command), so scratch files anywhere outside a checkout (the session
scratchpad, /tmp, the memory directory) and anything under a checkout's build/ are
allowed. A checkout is a directory holding this hook at tools/hooks/no_shell_edits.py.

Run `tools/hooks/no_shell_edits.py --self-test` after changing the patterns.
"""
import json
import os
import re
import sys

SOURCE_EXT = (r'\.(?:cpp|hpp|h|c|cc|py|md|cmake|txt|json|sh|ld|yml|yaml|toml|S)')
SOURCE_DIRS = ('libraries/', 'hal/', 'platforms/', 'examples/', 'tools/', 'tests/',
               'plan/', 'design/', 'research/', 'cmake/', '.claude/', '.github/',
               'CLAUDE.md', 'PLAN.md', 'README.md', 'CMakeLists.txt', 'CMakePresets.json')
MARKER = os.path.join('tools', 'hooks', 'no_shell_edits.py')

IN_PLACE = re.compile(r'\b(?:sed\s+(?:-[A-Za-z]+\s+|-e\s+\S+\s+)*-[A-Za-z]*i|perl\s+-[A-Za-z]*i|'
                      r'perl\s+-[A-Za-z]*p[A-Za-z]*i)')
REDIRECT = re.compile(r'(?:>>?|\btee\s+(?:-a\s+)?)\s*["\']?([^\s"\'|;&<>()]+' + SOURCE_EXT +
                      r')["\']?(?=$|[\s;|&)])')
INLINE_PY = re.compile(r'\bpython3?\s+(?:-\s|-\s*<<|-c\b|<<)')
PY_WRITE = re.compile(r'(?:\.write_text\(|\.write\(|open\([^)]*[\'"][wa]b?\+?[\'"])')
CD = re.compile(r'(?:^|[;&|(\n]\s*|&&\s*)cd\s+(["\']?)([^\s"\';&|)]+)\1')
# Variables that name scratch locations; any other variable may point into a checkout.
SCRATCH_VAR = re.compile(r'^\$\{?(?:TMP|TMPDIR|SCRATCH)\}?(?:/|$)')
ABS_PATH = re.compile(r'(?<![\w.])(?:~|/)[^\s"\'|;&<>(),]*')
SOURCE_EXT_TUPLE = ('.cpp', '.hpp', '.h', '.c', '.cc', '.py', '.md', '.cmake', '.txt', '.json',
                    '.sh', '.ld', '.yml', '.yaml', '.toml', '.S')
TARGET = re.compile(r'[^\s"\'|;&<>()]+' + SOURCE_EXT + r'\b')


def checkout_of(path):
    """The vtr checkout containing `path`, or None."""
    d = path
    while True:
        if os.path.isfile(os.path.join(d, MARKER)):
            return d
        parent = os.path.dirname(d)
        if parent == d:
            return None
        d = parent


def cwd_at(cmd, pos, cwd):
    """The working directory in effect at offset `pos` of `cmd`: `cwd`, changed by every
    `cd DIR` before `pos`. A `cd` to a variable or `-` makes it unknown (None); a `cd`
    inside a subshell `( ... )` that closes before `pos` does not count."""
    for m in CD.finditer(cmd[:pos]):
        before = cmd[:m.start() + 1]
        if before.count('(') > before.count(')') and \
                cmd.count(')', m.end(), pos) > cmd.count('(', m.end(), pos):
            continue  # the subshell ended before pos
        d = m.group(2)
        if d.startswith('$') or d == '-':
            return None
        d = os.path.expanduser(d)
        cwd = os.path.normpath(os.path.join(cwd, d)) if cwd else (d if os.path.isabs(d) else None)
    return cwd


def protected(target, cwd):
    """True when writing `target` would change a file of a checkout outside its build/."""
    if target.startswith('$'):
        # $TMP, $TMPDIR and $SCRATCH are scratch by convention; any other variable
        # ($CLAUDE_PROJECT_DIR, $ROOT) may name a checkout: refuse rather than guess.
        return not SCRATCH_VAR.match(target)
    t = os.path.expanduser(target)
    if not os.path.isabs(t):
        if cwd is None:
            return True  # unknown directory: refuse rather than guess
        t = os.path.join(cwd, t)
    t = os.path.normpath(t)
    root = checkout_of(os.path.dirname(t))
    if root is None:
        return False
    rel = os.path.relpath(t, root)
    return not (rel == 'build' or rel.startswith('build' + os.sep))


def verdict(cmd: str, cwd: str | None) -> str | None:
    """Returns why the command is refused, or None if it may run."""
    m = IN_PLACE.search(cmd)
    if m:
        targets = [(t.group(0), t.start()) for t in TARGET.finditer(cmd, m.end())]
        if not targets or any(protected(t, cwd_at(cmd, p, cwd)) for t, p in targets):
            return 'in-place edit (sed -i / perl -pi)'
    for r in REDIRECT.finditer(cmd):
        if protected(r.group(1), cwd_at(cmd, r.start(), cwd)):
            return f'shell redirect into {r.group(1)}'
    if INLINE_PY.search(cmd) and PY_WRITE.search(cmd):
        here = cwd_at(cmd, INLINE_PY.search(cmd).start(), cwd)
        in_checkout = here is None or checkout_of(here) is not None
        if in_checkout and any(d in cmd for d in SOURCE_DIRS):
            return 'inline Python writing a repository file'
        # From outside a checkout: an absolute path into one (not its build/).
        for p in ABS_PATH.findall(cmd):
            if p.endswith(SOURCE_EXT_TUPLE) and protected(p, here):
                return 'inline Python writing a repository file'
    return None


MESSAGE = """Blocked by tools/hooks/no_shell_edits.py: {why}.
Change repository files with Edit (exact replacement) or Write (new files, full rewrites).
In the main checkout Edit needs no prior Read; in a worktree, Read the file (any range)
first. Read ranges with Read offset/limit, not sed -n or cat. Files outside a checkout
(the scratchpad, /tmp) and under a checkout's build/ are not affected."""

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCRATCH_DIR = '/tmp/claude-scratch-example'
SELF_TEST = [  # (command, cwd, blocked?)
    ("sed -i 's/a/b/' libraries/tcp/src/tcp.cpp", ROOT, True),
    ("sed -i.bak -e 's/a/b/' PLAN.md", ROOT, True),
    ("sed -n 1,40p libraries/tcp/src/tcp.cpp", ROOT, False),
    ("sed -i 's/a/b/' /tmp/x/notes.md", ROOT, False),
    ("sed -i 's/a/b/' p.cpp", SCRATCH_DIR, False),
    ("cd " + SCRATCH_DIR + " && sed -i 's/a/b/' p.cpp", ROOT, False),
    ("cd libraries/net && sed -i 's/a/b/' tcp/src/tcp.cpp", ROOT, True),
    ("cat > libraries/tcp/src/tcp.cpp <<'EOF'\nint x;\nEOF", ROOT, True),
    ("cat >> plan/rules.md <<EOF\ntext\nEOF", ROOT, True),
    ("cat >> /tmp/claude/notes.md <<'EOF'\ntext\nEOF", ROOT, False),
    ("cat > consts.py <<'EOF'\nx=1\nEOF", SCRATCH_DIR, False),
    ("cd " + SCRATCH_DIR + " && cat > probe.cpp <<'EOF'\nint x;\nEOF", ROOT, False),
    ("cd build/review && digest.py s.jsonl > S4.txt", ROOT, False),
    ("cd build/review && echo x > ../../PLAN.md", ROOT, True),
    ("echo x > ~/.claude/projects/p/memory/MEMORY.md", ROOT, False),
    ("cd $TMP && echo x > a.md", ROOT, True),  # unknown directory after cd $VAR
    ('echo x > "$CLAUDE_PROJECT_DIR/PLAN.md"', SCRATCH_DIR, True),
    ("echo x > $ROOT/tools/x.py", SCRATCH_DIR, True),
    ("echo x > $TMPDIR/notes.md", ROOT, False),
    ("echo x > ${SCRATCH}/notes.md", ROOT, False),
    ("python3 -c \"open('" + ROOT + "/tools/x.py','w').write('')\"", SCRATCH_DIR, True),
    ("python3 -c \"open('" + ROOT + "/build/x.txt','w').write('')\"", SCRATCH_DIR, False),
    ("(cd /tmp && ls) && echo x > tools/x.py", ROOT, True),
    ("(cd " + SCRATCH_DIR + " && echo x > a.md)", ROOT, False),
    ("ls\ncd " + SCRATCH_DIR + "\ncat > x.md <<EOF\nx\nEOF", ROOT, False),
    ("echo hi | tee tools/x.py", ROOT, True),
    ("tools/check.py test tcp_test > build/logs/out.txt 2>&1", ROOT, False),
    ("tools/check.py test tcp_test > " + ROOT + "/build/logs/out.txt", SCRATCH_DIR, False),
    ("echo x > " + ROOT + "/tools/x.py", SCRATCH_DIR, True),
    ("python3 - <<'EOF'\np='libraries/tcp/src/tcp.cpp'\ns=open(p).read()\n"
     "open(p,'w').write(s.replace('a','b'))\nEOF", ROOT, True),
    ("python3 - <<'EOF'\nopen('tests/x.txt','w').write('y')\nEOF", SCRATCH_DIR, False),
    ("python3 - <<'EOF'\nimport json\nprint(json.load(open('tools/check-deps/rules.json')))\nEOF",
     ROOT, False),
    ("python3 -c \"import pathlib; pathlib.Path('plan/x.md').write_text('y')\"", ROOT, True),
    ("grep -rn 'x > y' libraries/tcp", ROOT, False),
    ("git commit -m 'tcp: fix a > b in tcp.cpp'", ROOT, False),
    ("clang-format-20 -i libraries/tcp/src/tcp.cpp", ROOT, False),
]


def main() -> int:
    if len(sys.argv) > 1 and sys.argv[1] == '--self-test':
        bad = [(c, d, want) for c, d, want in SELF_TEST if (verdict(c, d) is not None) != want]
        for c, d, want in bad:
            print(f'[FAIL] expected {"block" if want else "allow"} in {d}: {c!r}')
        print('[ok] hook self-test' if not bad else f'{len(bad)} failed')
        return 1 if bad else 0
    try:
        data = json.load(sys.stdin)
    except ValueError:
        return 0
    if data.get('tool_name') != 'Bash':
        return 0
    why = verdict(data.get('tool_input', {}).get('command', ''), data.get('cwd') or os.getcwd())
    if why:
        print(MESSAGE.format(why=why), file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
