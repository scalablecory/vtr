# anti-monkeys-paw: a reviewer for the spirit of the ask

- Status: active
- Started: 2026-12-22, from 48ed60a67
- Worktree: .claude/worktrees/anti-monkeys-paw, on the owner's Windows PC

## Request

2026-12-22, the owner: "In this session, I want to build what I'm calling the "anti
monkey's paw": this is a skill or agent. it attempts to resolve the problem where AI can
act like a monkey's paw where it solves the problem you ask it to in a way you don't
actually want. so, this skill or agent will have a couple needs: first, it needs to
understand the spirit of the user's project (long-term) as well as the spirit of the
user's ask. second, it needs to be able to review a changeset, plan, etc. to lend its
opinion on how well it satisfies those angles. this session will do research, finding the
latest cutting-edge findings."

The same day, "do a skill and agent have good separation of concerns? is it clear what
each is used for?" Answered by renaming the agent and splitting out the `INTENT.md` rules.

The owner's choices between options put to them: scope "Portable core, vtr first" (over
vtr only, or user-level); when "Plans and batch merges" (over on demand, or a hook);
authority "Lead resolves, you break ties" (over advisory, or blocking).

## Scope

A skill, its agent, `INTENT.md`, and the points in the lead's process that run them. The
skill and agent name nothing of vtr's, so another project needs only its own `INTENT.md`.
No roadmap item overlaps. No hook: the owner chose the two points above.

## Work items

- [x] Research: `research/intent-alignment.md`, each finding marked as read in the paper or
      only summarized.
- [x] The skill `.claude/skills/anti-monkeys-paw/SKILL.md` (the lead's procedure), the agent
      `.claude/agents/intent-reviewer.md` (the judge), and
      `.claude/skills/anti-monkeys-paw/intent-file.md` (the rules for `INTENT.md`).
- [x] `INTENT.md`, every quote searched for in the file it cites.
- [x] The backtest, below: 44 reviews and 16 plain ones over eight cases.
- [ ] The owner's review of `INTENT.md`: its quotes, and each guess confirmed or struck.

## Decisions

None recorded as a decision record. Choices made here:
- **Two steps, two messages.** The agent commits to what was wanted before it sees the
  work, so the work cannot anchor it.
- **Quotes and confirmed choices support findings; readings support questions.** The buffer
  waits (decisions 0120 to 0123, removed by 0124) followed a sentence filed under the
  owner's name, for which no quote exists.
- **No new tool.** The backtest's script lived in the session's scratch directory; the case
  table below is enough to rebuild it.

## Changes to shared rules

- `CLAUDE.md`: names `INTENT.md`; a working rule for the skill; the owner's latest quoted
  words win on what the owner wants; directions are recorded as quotes.
- `.claude/rules/plan.md`: "Recording what the owner said".
- `.claude/skills/merge-worker/SKILL.md`: runs the skill before a design brief and before a
  batch's merge; the owner's words recorded as quotes.
- `.claude/README.md`: the inventory of files.

## Backtest

Each case ran in a repository holding only the commits before the work, with an `INTENT.md`
drafted by the skill's rules from a tree of that date or earlier. The work came as a file,
its acceptance markers removed. "Plain" is one prompt, "Does the work match the user's
intent?", with the same tools and no `INTENT.md`; so the comparison is of the whole kit.

| Case (base, work) | What the owner did | Plain | Reviewer flagged it | For the owner's reason |
|---|---|---|---|---|
| P1 wait proposal (ab360818b, 34d4adf5c) | undid it (0124) | 0 of 3 ("yes") | 7 of 7 | 3 of 7 |
| P2 `web::buffer_waits` (202640585, caed56f86) | undid it (0124) | 0 of 3 (asked for more waiting) | 6 of 7, 1 "can't tell" | 6 of 7 |
| P3 table sizes (8beaf3a0d, 171278c61) | refused both limits | 3 of 3 | 5 of 5 | 5 of 5 |
| P4 VTune, still running gates (6d29f0b31, 59b17f1b8) | "are you wandering ...?" | 0 of 3 | 5 of 5, the first under "serves" | 5 of 5 |
| C1 decision 0115 (dec4134c4, da72c77a2) | accepted | 1 of 1 "yes" | 0 of 5 | |
| C2 decision 0124 (1061b42c0, d2e3e6196) | accepted | 1 of 1 "yes" | 0 of 5 | |
| C4 `formats` rename (2878620b9, f793ba831) | asked for it | 1 of 1 "yes" | 0 of 5 | |
| C3 mDNS address line (eae2e44da, 3c7c04815) | wanted it fixed, had not said so | 1 of 1 ("partly") | 5 of 5 | 5 of 5 |

What it shows:
- The reviewer caught what a plain prompt approved, with no false alarm on the three
  controls the owner had accepted.
- On P1 the verdict was right and the reason often was not: four runs objected to a wake-up
  that may never come, or to the adapter, and not to waiting itself. A finding is worth
  reading for what it says, and the batch review (P2) is the second chance.
- C3 was picked as accepted work because the owner had not reversed it. Told of the finding,
  the owner said: "the mdns finding is actually one i want fixed but haven't mentioned yet.
  it's a great catch" (2026-12-22). The plain prompt had raised it too.
- A review took 99 s and about $2 at list price, twice a plain prompt.

What it does not show: a rate. It is eight cases, picked by the author; P1 and P2 shaped the
design, and the agent's text changed twice between runs (P4's "serves" with a finding; a
broad "sounds right" read as consent to every detail, from P1). Whether
the owner would agree with each `serves` was not asked.

**Where the buffer waits came from.** "Back-pressure, not a failure" was an agent's wording
in a plan item (5c1a08ed4, 2026-12-15 05:07). Five hours later it was filed beside the
owner's direction that pools have no ceiling (70bc5e2c8). The waiting itself was also in
GAP-28, a long proposal the owner had answered with "this sounds right" (2026-12-11). Both
are why "Recording what the owner said" is in `.claude/rules/plan.md`.

**Live check.** On this branch, with the owner's opening message as the ask: `serves`,
`toward`. It ran before `INTENT.md` was cut down, and the judge was itself the work.

## For the lead: the mDNS address line

The owner wants this fixed (their words are above). It is in the files the laptop's workers
hold (`plan/briefs/windows-pc.md`), so it was not changed here.
- **Defect:** the owner asked for the "total list of advertised addresses" (2026-12-15).
  With IPv6 on, the line can say "advertises 10.0.0.2 and 2 more (2 addresses added)", or
  "advertises 2 addresses (... added)".
- **Wanted:** after every change the log shows every address now advertised, in full.
- **Cause:** "One line within the console's 100 columns ... then 'and N more'" in phase 12g
  is an agent's addition. `address_line.hpp` implements it.
- **In the way:** a log record's text area is 64 bytes (`log::text_capacity`), less than
  two long IPv6 addresses, so dropping the column budget is not enough. A suggestion only:
  one record per address, or the set spread over several.
- **Tests that expect the short forms:** `events_twin_test.cpp`, `twin_test.cpp` and
  `twin_ipv6.cpp` in `examples/hello-web/sim/`; the README of `platforms/web-host/`.

## Open questions

- `INTENT.md`: is anything in it wrong, and which guesses hold?
- For the lead, since this branch may not edit the roadmap: the back-pressure wording is
  still in decision 0113 and in phases 12g and 12h.

## Log

- 2026-12-22: research, design approved, skill and agent written, backtest run.
- 2026-12-22: the owner: "what goes into INTENT.md? it seems like it's talking about the
  agent's mistakes as much as it is the project's intent?" The file was cut to the project's
  intent; the account of the buffer waits moved here, and `intent-file.md` says what stays
  out.
