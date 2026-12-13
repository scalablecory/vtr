# 8. What past sessions show

The navigability survey of 2026-12-11 ended with "not examined: how much context a real
task consumes". The transcripts answer part of that. This chapter measures what the
agents that built this repository did, from all 150 transcripts in
`~/.claude/projects/-home-cory-src-vtr/` (21 lead sessions and 129 sub-agents, 95,387
tool calls, 2026-12-06 to 2026-12-13). It counts tool calls. It does not judge the
sessions' work, and it did not read their prose.

## 8.1 How agents find things here

| Per session (median) | Lead (21) | Sub-agent (129) |
|---|---|---|
| Tool calls | 729 | 233 |
| Tool calls before the first edit | 20 | 46 |
| Searches (`grep`, `rg`) | 91 | 62 |
| Read calls | 43 | 31 |
| Distinct files read with Read | 24 | 16 |
| Text returned by Read | 0.22 MB | 0.21 MB |
| Tool error rate | 0.9% | 1.3% |
| Context compactions (total) | 82 | 60 |

Three things stand out.

**Agents navigate by search, not by map.** 13,207 Bash `grep` commands against 465 uses
of `tools/check.py list`, the tool built to replace guessing. A lead session searches
91 times. Every search that a README table, a `## Files` section or a predictable name
would have made unnecessary costs a turn and returns text into the context.

**Agents read windows, not files.** Of 7,629 Read calls, the most-read files were
almost never read whole: `sim.cpp` 130 reads and none whole, `ipv6_test.cpp` 96 and none
whole, `tcp.cpp` 91 and one whole, `stack.hpp` 79 and one whole. On top of that come
4,492 `sed -n 'A,Bp'` commands, which is the same operation through the shell. So an
agent usually sees 50 to 200 lines around a search hit. **What an agent can learn about a
function is what sits within a screen of it.** A contract stated once at the top of a
1,600-line header is, in practice, not read by the agent that edits line 1,200. This
single fact is the strongest argument in this review for comments at the declaration
([chapter 4](04-comments.md)) and against large files.

**A sub-agent pays twice as much to start.** 46 calls before the first edit against 20
for a lead. A sub-agent starts with the task text and `CLAUDE.md` and has to rebuild the
lead's picture. Better briefs and a shorter path from task to file shorten this more
than anything in the code does.

## 8.2 Where the context goes

Text returned to agents, by source: Bash output 40.7 MB, Read 36.5 MB, everything else
under 5 MB. The files that returned the most text through Read:

| File | Text returned | Reads | Size at the time |
|---|---|---|---|
| `netstack/tests/ipv6_test.cpp` | 0.76 MB | 96 | 4,985 lines (since split) |
| `examples/web-app/sim.cpp` | 0.73 MB | 130 | about 2,600 (since split) |
| `tcp/src/tcp.cpp` | 0.60 MB | 91 | 2,297 (since split) |
| `netstack/src/stack_ipv6.cpp` | 0.43 MB | 46 | 1,922 (since split) |
| `plan/phase-13b-emulated-devices.md` | 0.41 MB | 94 | 663 lines |
| `http/include/vtr/http/server.hpp` | 0.41 MB | 64 | |
| `hal/virtio/include/vtr/virtio/net.hpp` | 0.36 MB | 19 | 1,110 lines |
| `net/stack.hpp` | 0.35 MB | 79 | 1,643 lines |
| `tcp/tests/tcp_test.cpp` | 0.34 MB | 57 | 5,101 (since split) |
| `storage/fat/fat.hpp` | 0.32 MB | 22 | 1,782 lines |
| `tls/connection.hpp` | 0.29 MB | 57 | 996 lines |
| `.claude/skills/new-library/SKILL.md` | 0.29 MB | 36 | 197 lines, read whole 22 times |

Two patterns:

- The list is the size-rule exception list. The files the 2026-12-11 survey called too
  large are the ones that cost the most context, which confirms that survey with use
  data. Five have been split since. `stack.hpp`, `server.hpp`, `virtio/net.hpp`,
  `fat.hpp` and `tls/connection.hpp` have not.
- Process documents are in the top dozen. A phase file was read 94 times and returned
  more text than `stack.hpp`. `PLAN.md` was read 50 times, `plan/rules.md` 40 (19 whole),
  the `new-library` skill 36. Plan and rule text is a real share of what agents carry,
  and [chapter 7](07-documents-and-plan.md) shows that most of a phase file is history.

The most-read non-source files are also a list of where knowledge is hard to find:
`tools/check.py` was read 57 times and `tools/test-runner/qemu_run.py` 31, which means
agents read the tools' source to learn their flags; `examples/web-app/CMakeLists.txt`
was read 44 times because it is the only index of its tests; `cmake/registry.json` 27
and `cmake/vtr.cmake` (87 `sed -n` reads) because the CMake helpers have no reference.

## 8.3 Which rules hold

`CLAUDE.md` has had these rules since 2026-12-07 or soon after. The transcripts say
which ones changed behaviour.

| Rule | Enforced by | What happened |
|---|---|---|
| "Change files with Edit or Write, never `sed -i`, heredocs, Python patch scripts" | A hook that refuses the command | 129 attempts, all refused, and they do not grow with volume (10, 24, 11, 20, 29, 9 on the six days with dated events, while calls tripled; the other 26 are in transcripts without timestamps). Each refusal is one wasted call, then the agent complies. The rule holds. |
| "Read part of a file with Read `offset`/`limit`, not `sed -n` or `cat`" | Nothing | 4,492 `sed -n` reads and 3,120 `cat` commands. `sed -n` ran at 600 to 1,200 a day from the first day to the last, about 0.6 per Read call. The rule did not change behaviour. |
| "Never `sleep N; cat log` to poll" | Nothing (the harness blocks some forms) | `sleep` in commands rose: 8, 13, 20, 3, 149, 229, 130 per day. |
| "Don't filter `check.py` output through `grep` or `tail`" | Nothing | Not measured exactly; 13,674 commands contain `head` or `tail`. |
| "Don't guess names: `tools/check.py list`" | Nothing | 465 uses against 13,207 greps. Used, but it is not the first reflex. |
| "Don't start a job that outlives its timeout in the foreground" | Nothing | 241 Bash timeouts: 176 are `tools/wait.py` itself running past the Bash limit, 40 are `timeout 175 ...` wrappers. |

The pattern is plain: **a rule with a hook is followed; a rule in prose is followed
when it is convenient.** The prose rules that failed are all "use tool A, not the shell
habit B". Agents have strong shell habits, and `CLAUDE.md` is 337 lines read once at the
start of a session that then runs for 700 calls and several compactions.

This is not an argument for more hooks everywhere. `sed -n` on a file is harmless: it
costs a little context, and the owner sees what was read just as with Read. The lesson
is to decide, for each rule, whether it matters enough to enforce. If it does, enforce
it with a hook or a check. If it does not, delete it, because every unenforced rule
dilutes the ones that matter ([chapter 9](09-rules-and-skills.md)).

## 8.4 Errors

1,060 tool errors in 95,387 calls (1.1%). By kind:

| Kind | Count | Cause |
|---|---|---|
| Bash: command failed | 361 | 114 are `check.py test` reporting a failing test, which is the tool working |
| Bash: timeout | 241 | `wait.py` and `timeout`-wrapped waits longer than the Bash limit |
| Bash: refused by the shell-edit hook | 129 | 56 inline Python writers, 26 `sed -i`, the rest redirects |
| Edit: string not found | 52 | The file changed (formatter, merge) or the agent wrote the text from memory |
| Edit or Write: file not read first | 61 | The worktree rule: Edit needs a prior Read there |
| Edit: file modified since read | 22 | `lint --fix` and `gate` reformat under the agent |
| Edit: string not unique | 17 | |
| Read or Bash: file missing | 51 | Wrong path: 30 of them in Bash |
| Other and unclassified | 126 | |

The rate is low. 35,248 edits with 156 failures (0.4%) says that exact-string editing
works well in this code base, which in turn says the code is formatted consistently and
lines are distinctive.

The two error classes worth acting on are the ones the harness or the tree causes:

- **61 "not read first" errors** come from one fact: a worktree needs a Read before an
  Edit and the main checkout does not. `CLAUDE.md` and `vtr-worker.md` both say so, and
  agents still trip on it, because the rule differs by where the agent is standing.
- **176 `wait.py` timeouts.** The tool that exists so agents do not poll is itself
  called with waits longer than the shell allows. `wait.py` should cap its own wait
  below the Bash limit and exit with a "still waiting" status that is not an error, or
  the rule should say to run it with `run_in_background`.

## 8.5 What the transcripts cannot say

- Whether a session's work was right. That is what `plan/reviews/` is for.
- Token counts. The transcripts record text sizes, not tokens; 1 MB of source is very
  roughly 250,000 to 300,000 tokens.
- Why an agent searched. A search that confirms something is not waste. The counts
  bound the navigation cost from above.
- About 47% of the events carry no timestamp (older sub-agent transcripts), so the
  per-day figures cover the rest.

## 8.6 A measure to keep

The numbers in 8.1 are cheap to produce (the scan takes 70 seconds over 933 MB) and
they are the only direct measure of workability this repository has. Everything else
(file sizes, comment coverage, README sections) is a proxy for them.
[Chapter 12](12-recommendations.md) proposes keeping four of them as a trend, taken at
each milestone: calls before the first edit, searches per session, text read per
session, and the tool error rate, for lead sessions and sub-agents separately. If a
change to the rules or the layout is meant to make agents faster, these should move.
