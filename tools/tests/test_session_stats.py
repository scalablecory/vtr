"""tools/sessions/stats.py: the four session numbers of phase 13h's E2."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "sessions"))
import stats


def use(call_id, name, **tool_input):
    return {"type": "tool_use", "id": call_id, "name": name, "input": tool_input}


def result(call_id, text, error=False):
    return {"type": "tool_result", "tool_use_id": call_id, "content": text,
            "is_error": error}


def line(role, blocks, timestamp=None):
    record = {"type": role, "message": {"role": role, "content": blocks}}
    if timestamp:
        record["timestamp"] = timestamp
    return json.dumps(record)


LEAD = [
    line("user", "start", "2026-12-10T10:00:00Z"),
    line("assistant", [use("a", "Read", file_path="x")]),
    line("user", [result("a", "12345")]),
    # A streamed message repeats on a second line: counted once.
    line("assistant", [use("b", "Bash", command="git log | grep fix")]),
    line("assistant", [use("b", "Bash", command="git log | grep fix")]),
    line("user", [result("b", "boom", error=True)]),
    line("assistant", [use("c", "Grep", pattern="x")]),
    line("assistant", [use("d", "Bash", command="echo program_grep")]),
    line("assistant", [use("e", "Edit", file_path="x")]),
    line("user", [result("e", "ok")]),
    line("assistant", [use("f", "Read", file_path="y")]),
    line("user", [result("f", [{"type": "text", "text": "abc"},
                               {"type": "image", "source": {}}])]),
    # A later edit does not move the first.
    line("assistant", [use("g", "Write", file_path="z")]),
    "not json",
]

AGENT = [
    line("user", "task", "2026-12-12T10:00:00Z"),
    line("assistant", [use("g", "Bash", command="rg foo src")]),
    line("assistant", [use("h", "Bash", command="ls")]),
]


class SessionStats(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        root = Path(self.dir.name)
        (root / "lead.jsonl").write_text("\n".join(LEAD) + "\n")
        (root / "lead" / "subagents").mkdir(parents=True)
        (root / "lead" / "subagents" / "agent-1.jsonl").write_text("\n".join(AGENT) + "\n")
        self.root = root

    def tearDown(self):
        self.dir.cleanup()

    def test_lead_session_counts(self):
        session = stats.scan(self.root / "lead.jsonl", "lead")
        self.assertEqual(session.calls, 7)
        self.assertEqual(session.calls_before_edit, 4)
        self.assertEqual(session.searches, 2)  # the grep pipe and the Grep tool
        self.assertEqual(session.read_bytes, 8)  # text blocks only
        self.assertEqual(session.errors, 1)
        self.assertEqual(session.start.isoformat(), "2026-12-10T10:00:00+00:00")

    def test_session_without_edit_is_left_out_of_that_median(self):
        session = stats.scan(self.root / "lead" / "subagents" / "agent-1.jsonl", "sub-agent")
        self.assertIsNone(session.calls_before_edit)
        summary = stats.summarize([session])
        self.assertEqual(summary["sessions_without_edit"], 1)
        self.assertIsNone(summary["calls_before_first_edit"])
        self.assertEqual(summary["searches"], 1)

    def test_window_selects_by_start(self):
        out = self.run_main("--since", "2026-12-11", "--json")
        self.assertEqual(out["lead"]["sessions"], 0)
        self.assertEqual(out["sub-agent"]["sessions"], 1)
        out = self.run_main("--until", "2026-12-11", "--json")
        self.assertEqual(out["lead"]["sessions"], 1)
        self.assertEqual(out["sub-agent"]["sessions"], 0)
        self.assertAlmostEqual(out["lead"]["error_rate_pooled"], 1 / 7)

    def test_medians_skip_sessions_without_edit(self):
        lead = stats.scan(self.root / "lead.jsonl", "lead")
        agent = stats.scan(self.root / "lead" / "subagents" / "agent-1.jsonl", "sub-agent")
        summary = stats.summarize([lead, agent])
        self.assertEqual(summary["calls_before_first_edit"], 4)
        self.assertEqual(summary["searches"], 1.5)
        self.assertEqual(summary["text_read_bytes"], 4)

    def test_the_waits_of_a_session_and_the_command_each_was_for(self):
        at = "2026-12-12T10:%s:00Z"
        notice = "<task-notification>\n<tool-use-id>b</tool-use-id>\n</task-notification>"
        path = self.root / "waits.jsonl"
        path.write_text("\n".join([
            line("user", "task", at % "00"),
            line("assistant", [use("a", "Bash", command="make\n  all"),
                               use("b", "Bash", command="soak", run_in_background=True)],
                 at % "05"),  # five minutes of its own: no wait
            line("user", [result("b", "in the background")], at % "05"),
            line("user", [result("a", "ok")], at % "08"),
            line("assistant", "the soak runs", at % "09"),
            json.dumps({"type": "attachment", "timestamp": at % "20"}),
            line("user", [{"type": "text", "text": notice}], at % "29"),
            line("assistant", "done", at % "29"),
            line("user", "the next task", at % "41"),
            line("user", "one more", at % "42"),  # a minute: under the limit
            "not json",
        ]) + "\n")
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            self.assertEqual(stats.main(["--waits", str(path), "--over", "120"]), 0)
        self.assertEqual(buffer.getvalue().splitlines(), [
            "3 wait(s) of 120 s or more, 35 min in all",
            "12-12 10:05    3.0 min  ran         make all",
            "12-12 10:09   20.0 min  background  soak",
            "12-12 10:29   12.0 min  message     "])

    def run_main(self, *args):
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            self.assertEqual(stats.main(["--project", str(self.root), *args]), 0)
        return json.loads(buffer.getvalue())


if __name__ == "__main__":
    unittest.main()
