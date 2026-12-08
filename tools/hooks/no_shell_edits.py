#!/usr/bin/env python3
"""PreToolUse hook for Bash: refuse shell commands that write or patch repository sources.

CLAUDE.md, "Files through the file tools": sources are changed with Edit and Write, so
every change shows as a diff and is checkpointed. This hook enforces it. It reads the hook
JSON on stdin and exits 2 (which blocks the call and returns stderr to the agent) when the
command would edit a file outside build/, /tmp or /dev by:

  - sed -i or perl -pi
  - a redirect (>, >>) or tee into a source or document file
  - inline Python (python3 - or -c) that writes a file under a source directory

Run `tools/hooks/no_shell_edits.py --self-test` after changing the patterns.
"""
import json
import re
import sys

SOURCE_EXT = (r'\.(?:cpp|hpp|h|c|cc|py|md|cmake|txt|json|sh|ld|yml|yaml|toml|S)')
SOURCE_DIRS = ('libraries/', 'drivers/', 'platforms/', 'examples/', 'tools/', 'tests/',
               'plan/', 'design/', 'research/', 'cmake/', '.claude/', '.github/',
               'CLAUDE.md', 'PLAN.md', 'README.md', 'CMakeLists.txt', 'CMakePresets.json')
SCRATCH = re.compile(r'^(?:/tmp/|/dev/|build/|\./build/|\$\{?TMP|\$\{?SCRATCH|/home/[^/]+/src/vtr/build/)')

IN_PLACE = re.compile(r'\b(?:sed\s+(?:-[A-Za-z]+\s+|-e\s+\S+\s+)*-[A-Za-z]*i|perl\s+-[A-Za-z]*i|'
                      r'perl\s+-[A-Za-z]*p[A-Za-z]*i)')
REDIRECT = re.compile(r'(?:>>?|\btee\s+(?:-a\s+)?)\s*["\']?([^\s"\'|;&<>()]+' + SOURCE_EXT +
                      r')["\']?(?=$|[\s;|&)])')
INLINE_PY = re.compile(r'\bpython3?\s+(?:-\s|-\s*<<|-c\b|<<)')
PY_WRITE = re.compile(r'(?:\.write_text\(|\.write\(|open\([^)]*[\'"][wa]b?\+?[\'"])')


def verdict(cmd: str) -> str | None:
    """Returns why the command is refused, or None if it may run."""
    if IN_PLACE.search(cmd):
        targets = re.findall(r'[^\s"\'|;&<>()]+' + SOURCE_EXT + r'\b', cmd)
        if not targets or any(not SCRATCH.match(t) for t in targets):
            return 'in-place edit (sed -i / perl -pi)'
    for m in REDIRECT.finditer(cmd):
        if not SCRATCH.match(m.group(1)):
            return f'shell redirect into {m.group(1)}'
    if INLINE_PY.search(cmd) and PY_WRITE.search(cmd) and any(d in cmd for d in SOURCE_DIRS):
        return 'inline Python writing a repository file'
    return None


MESSAGE = """Blocked by tools/hooks/no_shell_edits.py: {why}.
Change repository files with Edit (exact replacement; no prior Read is needed in the working
directory) or Write (new files, full rewrites). Read ranges with Read offset/limit, not
sed -n or cat. Scratch files under /tmp or build/ are not affected."""

SELF_TEST = [
    ("sed -i 's/a/b/' libraries/tcp/src/tcp.cpp", True),
    ("sed -i.bak -e 's/a/b/' PLAN.md", True),
    ("sed -n 1,40p libraries/tcp/src/tcp.cpp", False),
    ("sed -i 's/a/b/' /tmp/x/notes.md", False),
    ("cat > libraries/tcp/src/tcp.cpp <<'EOF'\nint x;\nEOF", True),
    ("cat >> plan/rules.md <<EOF\ntext\nEOF", True),
    ("cat >> /tmp/claude/notes.md <<'EOF'\ntext\nEOF", False),
    ("echo hi | tee tools/x.py", True),
    ("tools/check.py test tcp_test > build/logs/out.txt 2>&1", False),
    ("python3 - <<'EOF'\np='libraries/tcp/src/tcp.cpp'\ns=open(p).read()\n"
     "open(p,'w').write(s.replace('a','b'))\nEOF", True),
    ("python3 - <<'EOF'\nimport json\nprint(json.load(open('tools/check-deps/rules.json')))\nEOF",
     False),
    ("python3 -c \"import pathlib; pathlib.Path('plan/x.md').write_text('y')\"", True),
    ("grep -rn 'x > y' libraries/tcp", False),
    ("git commit -m 'tcp: fix a > b in tcp.cpp'", False),
    ("clang-format-20 -i libraries/tcp/src/tcp.cpp", False),
]


def main() -> int:
    if len(sys.argv) > 1 and sys.argv[1] == '--self-test':
        bad = [(c, want) for c, want in SELF_TEST if (verdict(c) is not None) != want]
        for c, want in bad:
            print(f'[FAIL] expected {"block" if want else "allow"}: {c!r}')
        print('[ok] hook self-test' if not bad else f'{len(bad)} failed')
        return 1 if bad else 0
    try:
        data = json.load(sys.stdin)
    except ValueError:
        return 0
    if data.get('tool_name') != 'Bash':
        return 0
    why = verdict(data.get('tool_input', {}).get('command', ''))
    if why:
        print(MESSAGE.format(why=why), file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
