#!/usr/bin/env python3
"""The four workability numbers of this project's sessions (phase 13h, item E2).

Chapter 8 of the agent-workability review (plan/reviews/2026-12-13-agent-workability/)
keeps four numbers as a trend, for lead sessions and sub-agents separately:

  calls before the first edit  tool calls made before the first Edit, Write,
                               MultiEdit or NotebookEdit (sessions with no edit are
                               left out of this median and counted apart)
  searches                     Grep tool calls, plus Bash commands that run grep, egrep,
                               fgrep or rg (one command counts once)
  text read                    bytes of text the Read tool returned
  tool error rate              tool results marked as errors, over tool calls

Each is a median over sessions; the error rate is also given pooled over all calls.
A lead session is <projects>/<uuid>.jsonl, a sub-agent <projects>/<uuid>/subagents/*.jsonl.
A session's start is its first timestamp, or the file's modification time when it has
none (older sub-agent transcripts), and --since/--until select sessions by start.

  stats.py                                  # every session, a table
  stats.py --until 2026-12-13T20:00         # the "before" window of a change
  stats.py --since 2026-12-14 --json        # the "after" window, as JSON
  stats.py --waits SESSION.jsonl            # each wait over a minute, and for which command

To compare a change: take --until at the change's merge time for "before", and --since
the same time for "after", once enough sessions have run on the new layout. A streamed
assistant message is split over several lines with one content block each, so tool
calls are counted by id, not by line.
"""
from __future__ import annotations

import argparse
import dataclasses
import datetime as dt
import json
import pathlib
import re
import statistics
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import waits  # noqa: E402  --waits

# The transcripts of the main checkout's sessions, also when this runs in a worktree of it.
CHECKOUT = str(pathlib.Path(__file__).resolve().parents[2]).split("/.claude/worktrees/")[0]
DEFAULT_PROJECT = (pathlib.Path.home() / ".claude" / "projects" /
                   re.sub(r"[^A-Za-z0-9]", "-", CHECKOUT))
EDIT_TOOLS = {"Edit", "Write", "MultiEdit", "NotebookEdit"}
SEARCH_COMMAND = re.compile(r"(?:^|[\s|;&(`])(?:grep|egrep|fgrep|rg)(?=\s)")


@dataclasses.dataclass
class Session:
    path: pathlib.Path
    kind: str  # "lead" or "sub-agent"
    start: dt.datetime | None = None
    calls: int = 0
    calls_before_edit: int | None = None
    searches: int = 0
    read_bytes: int = 0
    errors: int = 0


def parse_time(text: str) -> dt.datetime:
    """An ISO date or date-time; naive values are UTC."""
    value = dt.datetime.fromisoformat(text.replace("Z", "+00:00"))
    return value if value.tzinfo else value.replace(tzinfo=dt.timezone.utc)


def result_bytes(content) -> int:
    if isinstance(content, list):
        return sum(len(str(b.get("text", "")).encode()) for b in content
                   if isinstance(b, dict))
    return len(str(content or "").encode())


def is_search(name: str, tool_input: dict) -> bool:
    if name == "Grep":
        return True
    return name == "Bash" and bool(SEARCH_COMMAND.search(tool_input.get("command", "")))


def scan(path: pathlib.Path, kind: str) -> Session:
    session = Session(path, kind)
    seen: set[str] = set()
    tool_of: dict[str, str] = {}
    with path.open(encoding="utf-8", errors="replace") as lines:
        for line in lines:
            try:
                record = json.loads(line)
            except json.JSONDecodeError:
                continue
            if session.start is None and record.get("timestamp"):
                try:
                    session.start = parse_time(record["timestamp"])
                except ValueError:
                    pass
            message = record.get("message")
            if not isinstance(message, dict) or not isinstance(message.get("content"), list):
                continue
            for block in message["content"]:
                if not isinstance(block, dict):
                    continue
                if block.get("type") == "tool_use":
                    call_id = block.get("id") or f"line{len(seen)}"
                    if call_id in seen:
                        continue
                    seen.add(call_id)
                    name = block.get("name", "")
                    tool_of[call_id] = name
                    if name in EDIT_TOOLS and session.calls_before_edit is None:
                        session.calls_before_edit = session.calls
                    session.calls += 1
                    if is_search(name, block.get("input") or {}):
                        session.searches += 1
                elif block.get("type") == "tool_result":
                    if block.get("is_error"):
                        session.errors += 1
                    if tool_of.get(block.get("tool_use_id", "")) == "Read":
                        session.read_bytes += result_bytes(block.get("content"))
    if session.start is None:
        session.start = dt.datetime.fromtimestamp(path.stat().st_mtime, dt.timezone.utc)
    return session


def transcripts(project: pathlib.Path):
    for path in sorted(project.glob("*.jsonl")):
        yield path, "lead"
    for path in sorted(project.glob("*/subagents/*.jsonl")):
        yield path, "sub-agent"


def median(values) -> float | None:
    values = list(values)
    return statistics.median(values) if values else None


def summarize(sessions: list[Session]) -> dict:
    active = [s for s in sessions if s.calls]
    calls = sum(s.calls for s in active)
    return {
        "sessions": len(active),
        "sessions_without_edit": sum(1 for s in active if s.calls_before_edit is None),
        "calls_before_first_edit": median(s.calls_before_edit for s in active
                                          if s.calls_before_edit is not None),
        "searches": median(s.searches for s in active),
        "text_read_bytes": median(s.read_bytes for s in active),
        "error_rate": median(s.errors / s.calls for s in active),
        "error_rate_pooled": (sum(s.errors for s in active) / calls) if calls else None,
        "tool_calls": median(s.calls for s in active),
    }


def fmt(key: str, value) -> str:
    if value is None:
        return "-"
    if key.startswith("error_rate"):
        return f"{100 * value:.2f}%"
    if key == "text_read_bytes":
        return f"{value / 1e6:.3f} MB"
    return f"{value:g}"


ROWS = [
    ("sessions", "Sessions with a tool call"),
    ("tool_calls", "Tool calls (median)"),
    ("calls_before_first_edit", "Calls before the first edit (median)"),
    ("sessions_without_edit", "Sessions with no edit"),
    ("searches", "Searches (median)"),
    ("text_read_bytes", "Text returned by Read (median)"),
    ("error_rate", "Tool error rate (median)"),
    ("error_rate_pooled", "Tool error rate (pooled)"),
]


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--project", type=pathlib.Path, default=DEFAULT_PROJECT,
                        help="the transcript directory (default: %(default)s)")
    parser.add_argument("--since", type=parse_time, help="sessions starting at or after")
    parser.add_argument("--until", type=parse_time, help="sessions starting before")
    parser.add_argument("--json", action="store_true", help="print JSON, not a table")
    parser.add_argument("--waits", type=pathlib.Path, metavar="FILE",
                        help="instead: what the session of this transcript waited for")
    parser.add_argument("--over", type=float, default=60, metavar="SECONDS",
                        help="the shortest wait that --waits lists (default: %(default)g)")
    args = parser.parse_args(argv)

    if args.waits:
        with args.waits.open(encoding="utf-8", errors="replace") as lines:
            print(waits.report(waits.waits(lines, args.over), args.over))
        return 0
    groups: dict[str, list[Session]] = {"lead": [], "sub-agent": []}
    for path, kind in transcripts(args.project):
        session = scan(path, kind)
        if args.since and session.start < args.since:
            continue
        if args.until and session.start >= args.until:
            continue
        groups[kind].append(session)
    result = {kind: summarize(sessions) for kind, sessions in groups.items()}
    result["window"] = {"since": args.since.isoformat() if args.since else None,
                        "until": args.until.isoformat() if args.until else None}
    if args.json:
        json.dump(result, sys.stdout, indent=2)
        print()
        return 0
    print(f"| Per session | Lead | Sub-agent |\n|---|---|---|")
    for key, label in ROWS:
        print(f"| {label} | {fmt(key, result['lead'][key])} | "
              f"{fmt(key, result['sub-agent'][key])} |")
    return 0


if __name__ == "__main__":
    sys.exit(main())
