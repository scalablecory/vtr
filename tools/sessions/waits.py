"""What a session waited for (`stats.py --waits FILE`): each stretch of a transcript longer than a
limit that ended with a tool's result, a background job's notice or a message, with the command
that it was for. The model's own time (a stretch that ends with its words) is no wait."""
from __future__ import annotations

import datetime as dt
import json
import re

NOTICE = re.compile(r"<tool-use-id>([^<]+)</tool-use-id>")


def text_of(content) -> str:
    if isinstance(content, str):
        return content
    return "\n".join(str(b.get("text", "")) for b in content or [] if isinstance(b, dict))


def command(call: dict) -> str:
    given = call.get("input") or {}
    return " ".join(str(given.get("command") or given.get("description") or
                        given.get("file_path") or "").split()) or call.get("name", "?")


def waits(lines, limit: float):
    """[(start, seconds, kind, command)] of the transcript's `lines`; the kind is "ran" (in the
    foreground), "background" or "message" (the next work, with no command)."""
    calls, out, before = {}, [], None
    for line in lines:
        try:
            record = json.loads(line)
            now = dt.datetime.fromisoformat(record["timestamp"].replace("Z", "+00:00"))
        except (ValueError, KeyError, TypeError, AttributeError):
            continue
        message = record.get("message")
        if record.get("type") not in ("user", "assistant") or not isinstance(message, dict):
            continue
        content = message.get("content")
        blocks = [b for b in content if isinstance(b, dict)] if isinstance(content, list) else []
        for block in blocks:
            if block.get("type") == "tool_use":
                calls[block.get("id")] = command(block)
        start, before = before, now
        if start is None or (now - start).total_seconds() < limit or record["type"] != "user":
            continue
        result = next((b.get("tool_use_id") for b in blocks if b.get("type") == "tool_result"),
                      None)
        notice = NOTICE.search(text_of(content))
        kind = "ran" if result else "background" if notice else "message"
        out.append((start, (now - start).total_seconds(), kind,
                    calls.get(result or (notice and notice.group(1)), "")))
    return out


def report(found, limit: float) -> str:
    total = sum(w[1] for w in found)
    rows = [f"{len(found)} wait(s) of {limit:g} s or more, {total / 60:.0f} min in all"]
    for start, seconds, kind, what in found:
        rows.append(f"{start:%m-%d %H:%M}  {seconds / 60:5.1f} min  {kind:10}  {what[:150]}")
    return "\n".join(rows)
