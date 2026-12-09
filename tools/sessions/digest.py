#!/usr/bin/env python3
"""Reduce a Claude Code session transcript (.jsonl) to a compact, greppable timeline.

A transcript is tens of megabytes of JSON; reading it directly costs a whole context.
This prints one line per event (user prompt, assistant text, tool call, tool error,
compaction) with a sequence number, so a reviewer can read the session in chunks and
come back to a line by number.

  digest.py SESSION.jsonl > build/review/s.txt   # the timeline
  digest.py SESSION.jsonl --summary              # counts: tools, errors, edits per file, commits
  digest.py --find 'VTR S5'                      # which transcript has this title
  digest.py SESSION.jsonl --around 1234 --context 20   # full text of events near line 1234

Sessions live in ~/.claude/projects/<cwd with / as ->/<uuid>.jsonl. Thinking blocks are
stored empty, so the reasons behind an action come from assistant text, the compaction
summaries and the commands themselves.
"""
from __future__ import annotations

import argparse
import collections
import json
import pathlib
import re
import sys

PROJECTS = pathlib.Path.home() / ".claude" / "projects"


def clip(text: str, limit: int) -> str:
    text = " ".join(str(text).split())
    return text if len(text) <= limit else text[: limit - 3] + "..."


def tool_summary(name: str, inp: dict, width: int) -> str:
    if name == "Bash":
        return clip(inp.get("command", ""), width)
    if name in ("Read",):
        rng = ""
        if "offset" in inp or "limit" in inp:
            rng = f" [{inp.get('offset', 1)}+{inp.get('limit', '')}]"
        return inp.get("file_path", "") + rng
    if name == "Edit":
        old = inp.get("old_string", "")
        return f"{inp.get('file_path', '')} (-{len(old)}c +{len(inp.get('new_string', ''))}c)" + (
            " ALL" if inp.get("replace_all") else "")
    if name == "Write":
        return f"{inp.get('file_path', '')} ({len(inp.get('content', ''))}c)"
    if name in ("Agent", "Task"):
        return clip(f"{inp.get('subagent_type', '')}: {inp.get('description', '')}: {inp.get('prompt', '')}", width)
    if name == "Skill":
        return f"{inp.get('skill', '')} {inp.get('args', '')}"
    return clip(json.dumps(inp, ensure_ascii=False), width)


def result_text(block: dict) -> str:
    content = block.get("content", "")
    if isinstance(content, list):
        content = " ".join(c.get("text", "") for c in content if isinstance(c, dict))
    return str(content)


def events(path: pathlib.Path):
    """Yield (kind, timestamp, text, raw) in transcript order."""
    pending: dict[str, str] = {}
    with path.open(encoding="utf-8") as f:
        for line in f:
            try:
                d = json.loads(line)
            except json.JSONDecodeError:
                continue
            t = d.get("type")
            ts = (d.get("timestamp") or "")[5:16].replace("T", " ")
            if t == "system" and d.get("subtype") == "compact_boundary":
                yield "COMPACT", ts, "---- context compacted ----", d
            elif t == "custom-title":
                continue
            elif t == "user":
                msg = d.get("message", {})
                content = msg.get("content")
                if d.get("isCompactSummary"):
                    text = content if isinstance(content, str) else " ".join(
                        b.get("text", "") for b in content if isinstance(b, dict))
                    yield "SUMMARY", ts, text, d
                    continue
                if isinstance(content, str):
                    if d.get("isMeta") or content.startswith("<local-command") or content.startswith("<command-"):
                        if "<command-name>" in content or "<command-args>" in content:
                            yield "CMD", ts, content, d
                        continue
                    yield "USER", ts, content, d
                    continue
                for b in content or []:
                    if b.get("type") == "text" and not d.get("isMeta"):
                        yield "USER", ts, b.get("text", ""), d
                    elif b.get("type") == "tool_result":
                        name = pending.pop(b.get("tool_use_id"), "?")
                        text = result_text(b)
                        if b.get("is_error"):
                            yield "ERROR", ts, f"{name}: {text}", d
                        else:
                            yield "RESULT", ts, f"{name}: {text}", d
            elif t == "assistant":
                for b in d.get("message", {}).get("content", []):
                    if b.get("type") == "text" and b.get("text", "").strip():
                        yield "SAY", ts, b["text"], d
                    elif b.get("type") == "tool_use":
                        pending[b.get("id")] = b.get("name")
                        yield "TOOL", ts, (b.get("name"), b.get("input", {})), d


def timeline(path: pathlib.Path, width: int, results: bool) -> None:
    n = 0
    for kind, ts, payload, _ in events(path):
        n += 1
        if kind == "TOOL":
            name, inp = payload
            line = f"{name}: {tool_summary(name, inp, width)}"
        elif kind == "RESULT":
            # Bash failures that exit 0 still matter: show a short tail of test/build output.
            text = payload
            if not results and not re.search(r"FAIL|error:|Error|Traceback|exit code|timed out", text):
                continue
            line = clip(text, width // 2)
        elif kind in ("USER", "CMD"):
            line = clip(payload, 4000)
        elif kind == "SUMMARY":
            line = clip(payload, 6000)
        elif kind == "ERROR":
            line = clip(payload, width)
        else:
            line = clip(payload, width * 2)
        print(f"{n:6d} {ts} {kind:7s} {line}")


def summary(path: pathlib.Path) -> None:
    tools = collections.Counter()
    errors = collections.Counter()
    edits = collections.Counter()
    reads = collections.Counter()
    commits = []
    shell_patterns = collections.Counter()
    compactions = 0
    users = 0
    first = last = ""
    for kind, ts, payload, _ in events(path):
        first = first or ts
        last = ts or last
        if kind == "TOOL":
            name, inp = payload
            tools[name] += 1
            if name in ("Edit", "Write"):
                edits[inp.get("file_path", "")] += 1
            if name == "Read":
                reads[inp.get("file_path", "")] += 1
            if name == "Bash":
                cmd = inp.get("command", "")
                m = re.search(r"git commit[^\n]*?-m\s*\"?\$?\(?(?:cat <<'?EOF'?\n)?([^\n\"]+)", cmd)
                if "git commit" in cmd:
                    commits.append(f"{ts} {clip(m.group(1) if m else cmd, 100)}")
                head = cmd.strip().split()[0] if cmd.strip() else ""
                if head in ("cd",) and "&&" in cmd:
                    head = cmd.split("&&", 1)[1].strip().split()[0]
                shell_patterns[head] += 1
        elif kind == "ERROR":
            errors[clip(payload, 90)] += 1
        elif kind == "COMPACT":
            compactions += 1
        elif kind == "USER":
            users += 1
    print(f"span {first} .. {last}; user messages {users}; compactions {compactions}")
    print("tools:", ", ".join(f"{k} {v}" for k, v in tools.most_common()))
    print("bash heads:", ", ".join(f"{k} {v}" for k, v in shell_patterns.most_common(25)))
    print(f"errors ({sum(errors.values())}):")
    for k, v in errors.most_common(25):
        print(f"  {v:4d} {k}")
    print("most edited files:")
    for k, v in edits.most_common(25):
        print(f"  {v:4d} {k}")
    print("most read files:")
    for k, v in reads.most_common(15):
        print(f"  {v:4d} {k}")
    print(f"commits ({len(commits)}):")
    for c in commits:
        print("  " + c)


def around(path: pathlib.Path, centre: int, context: int) -> None:
    n = 0
    for kind, ts, payload, _ in events(path):
        n += 1
        if abs(n - centre) > context:
            continue
        if kind == "TOOL":
            name, inp = payload
            text = f"{name}: {json.dumps(inp, ensure_ascii=False)[:3000]}"
        else:
            text = str(payload)[:3000]
        print(f"=== {n} {ts} {kind}\n{text}")


def find(title: str) -> None:
    for p in sorted(PROJECTS.glob("*/*.jsonl")):
        with p.open(encoding="utf-8") as f:
            for line in f:
                if '"customTitle"' in line and title in line:
                    print(p, f"{p.stat().st_size // 1_000_000} MB")
                    break


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("session", nargs="?", type=pathlib.Path)
    ap.add_argument("--summary", action="store_true")
    ap.add_argument("--results", action="store_true", help="include successful tool results (clipped)")
    ap.add_argument("--width", type=int, default=240)
    ap.add_argument("--around", type=int)
    ap.add_argument("--context", type=int, default=10)
    ap.add_argument("--find")
    args = ap.parse_args()
    if args.find:
        find(args.find)
        return 0
    if not args.session:
        ap.error("session path required")
    if args.summary:
        summary(args.session)
    elif args.around:
        around(args.session, args.around, args.context)
    else:
        timeline(args.session, args.width, args.results)
    return 0


if __name__ == "__main__":
    sys.exit(main())
