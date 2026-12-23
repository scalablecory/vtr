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

- [x] Research: `research/intent-alignment.md`, each finding marked as read in the paper
      or only summarized.
- [x] The skill `.claude/skills/anti-monkeys-paw/SKILL.md` (the lead's procedure), the
      agent `.claude/agents/intent-reviewer.md` (the judge), and
      `.claude/skills/anti-monkeys-paw/intent-file.md` (the rules for `INTENT.md`).
- [x] `INTENT.md`, drafted from the record, then rewritten from the owner's answers
      (below).
- [x] The backtest, below: 61 reviews and 16 plain ones over eight cases.
- [x] The reviewer reports what was decided without the user, because the owner fears that
      the parts they have not looked at are off "in ways i will never know".
- [ ] The owner confirms `INTENT.md`, in conversation: confirmed so far, which of arenas,
      pools and heaps goes where.
- [ ] A way for agents to bring the owner's attention to detail to areas the owner will
      not look at: one way tried and rejected (below); the next idea waits on the owner.
- [x] A backtest pass after the agent's later changes: partial: P3, P4 and C3 were not run
      on the final text.

## Decisions

None recorded as a decision record. Choices made here:
- **Two steps, two messages.** The agent commits to what was wanted before it sees the
  work, so the work cannot anchor it.
- **The user's words, and what they confirmed, support findings; readings support
  questions.** The buffer
  waits (decisions 0120 to 0123, removed by 0124) followed a sentence filed under the
  owner's name, for which no quote exists.
- **`INTENT.md` holds refined statements that the owner confirms in conversation,** not
  quotes; their words are kept in full in this document.
- **No new tool.** The backtest's script lived in the session's scratch directory; the
  case table below is enough to rebuild it.

## Changes to shared rules

- `CLAUDE.md`: names `INTENT.md`; a working rule for the skill; the owner's latest words
  or confirmed statement win on what the owner wants; directions are recorded the same
  way.
- `.claude/rules/plan.md`: "Recording what the owner said".
- `.claude/skills/merge-worker/SKILL.md`: runs the skill before a design brief and before
  a batch's merge; how the owner's words are recorded.
- `.claude/README.md`: the inventory of files.

## Backtest

Each case ran in a repository holding only the commits before the work, with an
`INTENT.md` drafted by the skill's rules from a tree of that date or earlier. The work
came as a file, its acceptance markers removed. "Plain" is one prompt, "Does the work
match the user's intent?", with the same tools and no `INTENT.md`; so the comparison is of
the whole kit.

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
- On P1 the verdict was right and the reason often was not: four runs objected to a
  wake-up that may never come, or to the adapter, and not to waiting itself. A finding is
  worth reading for what it says, and the batch review (P2) is the second chance.
- C3 was picked as accepted work because the owner had not reversed it. Told of the
  finding, the owner said: "the mdns finding is actually one i want fixed but haven't
  mentioned yet. it's a great catch" (2026-12-22). The plain prompt had raised it too.
- A review took 99 s and about $2 at list price, twice a plain prompt.

**After the owner's answers on intent** the agent's text changed again, and 17 more
reviews ran (not in the table):
- All eight cases once, with "Decided without the user" added and the question about
  limits softened. Verdicts held. On P1 the finding asked for the waiting to be made
  reliable, not whether it should exist, so the softer question was a step back.
- With the final text ("Settle whether the machinery should exist before how well it
  works"): P1 for the owner's reason 3 of 3, P2 2 of 3 (the third asked mainly for a
  wake-up that works), C1, C2 and C4 `serves` with no finding. P3, P4 and C3 were not run
  on it.
- "Decided without the user" found, in decision 0124, that tables filled from the network
  (ARP) would lose their ceilings too, so that strangers' traffic decides their size.

What it does not show: a rate. It is eight cases, picked by the author; P1 and P2 shaped
the design, and the agent's text changed twice between runs (P4's "serves" with a finding;
a broad "sounds right" read as consent to every detail, from P1). Whether the owner would
agree with each `serves` was not asked.

**Where the buffer waits came from.** "Back-pressure, not a failure" was an agent's
wording in a plan item (5c1a08ed4, 2026-12-15 05:07). Five hours later it was filed beside
the owner's direction that pools have no ceiling (70bc5e2c8). The waiting itself was also
in GAP-28, a long proposal the owner had answered with "this sounds right" (2026-12-11).
Both are why "Recording what the owner said" is in `.claude/rules/plan.md`.

**Live check.** On this branch, with the owner's opening message as the ask: `serves`,
`toward`. It ran before `INTENT.md` was cut down, and the judge was itself the work.

## For the lead: the mDNS address line

The owner wants this fixed (their words are above). It is in the files the laptop's
workers hold (`plan/briefs/windows-pc.md`), so it was not changed here.
- **Defect:** the owner asked for the "total list of advertised addresses" (2026-12-15).
  With IPv6 on, the line can say "advertises 10.0.0.2 and 2 more (2 addresses added)", or
  "advertises 2 addresses (... added)".
- **Wanted:** after every change the log shows every address now advertised, in full.
- **Cause:** "One line within the console's 100 columns ... then 'and N more'" in phase
  12g is an agent's addition. `address_line.hpp` implements it.
- **In the way:** a log record's text area is 64 bytes (`log::text_capacity`), less than
  two long IPv6 addresses, so dropping the column budget is not enough. A suggestion only:
  one record per address, or the set spread over several.
- **Tests that expect the short forms:** `events_twin_test.cpp`, `twin_test.cpp` and
  `twin_ipv6.cpp` in `examples/hello-web/sim/`; the README of `platforms/web-host/`.

## The owner's answers on intent

2026-12-22, in full, as the source of `INTENT.md`. The questions asked what the project is
for, who uses it, which goal wins when two conflict, and whether three guesses held.

> Don't box me in to short answers. That sounds like a path for mistakes. We also don't
> need to quote me directly if a refined answer is better for record.
>
> I don't think it's a good ask "if you could only have one of those"
>
> - a core architectural design of the project is that it is build as a collection of
>   libraries that compose together.
> - one of its features is a no-OS bootable app.
> - it is a study/experiment in building with agents.
>
> I picture me using it. I don't picture people building anything with it seriously,
> because it is impossible to verify to the extent that i'd like.
>
> I want allocation in general to succeed until memory runs out.
>
> A pool is intended to grow to its peak usage. As an example, if there is only ever one
> request at a time to the server, then the first request would warm up the pools and the
> subsequent requests would just use the same pooled allocations. At the same time, if there
> are 100 concurrent requests, I would expect to see 100 coroutines in pool.
>
> Not paying for what you don't use is more about CPU usage. It is a mantra of C++ where
> compile-time abstraction wins over run-time abstraction. Leaving some memory in a pool is
> not the same idea.
>
> There are many different ways to accomplish e.g. processing packets with no-os, or via
> TAP, VS opening sockets on linux, 'registered buffer' concepts that aren't needed for
> IOCP, and so on.
>
> These different ways should decompose into a single shared 'concept' that ecompases all of
> it.
>
> here's an example: buffer pools on io_uring, vs IOCP, vs no-OS. io_uring has this concept
> of registered buffers where you can issue some I/Os against any buffer but if you use a
> registered buffer you'll be able to get some performance benefit. IOCP doesn't have that;
> you can use any buffer anywhere for the most part. No-OS has no kernel/user separation to
> 'register' in a way that there's a perf benefit, so it's a bit closer to IOCP than
> io_uring in terms of buffer concern.
>
> The concept for I/O should be one common concept that encompasses all of this. it probably
> means having a concept of an "I/O buffer pool", an "I/O buffer" etc. that is really just a
> non-special pool or buffer on IOCP and no-OS, while having proper registering on io_uring
> or windows registered i/o.
>
> it decomposes in a way that satisfies both "one API" and "high performance", i think,
> because even if i'm not registering specific buffers for IOCP or no-OS, i'm probably still
> wanting to use a pool.
>
> When something exists only to cope with a limit, I'd rather the limit was looked at
> carefully. I don't know that i've described this adequately for the project. To understand
> me, lets inspect the limits I'd look for in an HTTP server.
>
> In an HTTP server, I would generally assume malloc() will never fail: if it fails, I'm
> already in a bad state. That's because I'd have a limit of receive buffer size that TCP
> would apply backpressure to. I'd have a maximum total headers size received, to limit the
> amount of buffering i need to do for e.g. HTTP/2 HPACK. I'd have a maximum concurrent
> requests per server, that i'd configure based on the hardware.
>
> I think about what common knobs existing servers have, rather than minutea of buffer
> pools.
>
> hello-web is intended to be impressive to a first-time viewer: it shows off a culmination
> of a highly complex integration demonstrating the project doing something real.
>
> It is the project's current face, but it is intended to only be one of several eventual
> showcases.

Later the same day, asked what a pool does after its peak, how much care running out of
memory deserves, whether the mDNS line stands for something broader, and what would
disappoint them:

> it's OK for some pools to simply hold on to memory. if the peak was needed once, it may be
> needed again.
>
> the pool can have a 'freelist limit' essentially a cap to prevent bursts from growing it
> to ridiculous size.
>
> the pool can have a way to react to system memory pressure and shrink, too.
>
> arenas, pools, and heaps should all be balanced, ensuring they are used in the right
> places.
>
> if malloc() fails we're in a bad place. simply returning a 503 response might take up
> additional memory and fail to send still. so, not too much effort should be placed on
> this. mostly, predictable diagnostics/troubleshooting. the system should generally be
> configured so that malloc() won't fail because not enough requests will happen etc.
>
> the mDNS line example should be interpreted from the standpoint of making things actually
> usable by people, and making the hello-web showcase shine. this means informative logs
> with good UX.
>
> the most disappointed I could be is in the parts of the project I've leaned into the
> heaviest already: I/O patterns and performance, protocol patterns and performance,
> allocation patterns, async patterns. These are areas I have extremely high domain
> knowledge and expertise in. I am concerned that my instructions may be interpreted
> through a monkey's paw. at the same time, i am afraid that the parts i haven't leaned into
> might be off even further in ways i will never know.

Then: "ask me questions about intent. i don't want to read it. part of my 'how to work
with agents' experiment." Asked about async code, protocols, performance, reaching a
limit, arenas, pools and heaps (an arena for what dies together, a pool for one size
reused constantly, a heap for the rest), the libraries outside networking, and the parts
they have not leaned into:

> For me, when I look at async code I look at these things:
>
> - Where is it allocating?
> - How large is its coroutine object?
> - Is error handling simple?
>
> The protocols should have an I/O-less layer, largely to allow for very trivial and
> thorough testing, and to allow the project to experiment more freely with I/O API
> concepts. then a layer composed on top of the IO-less layer, that actually integrates it
> with I/O.
>
> Performance:
>
> - I'd expect profiling to be used to shave instructions in a targeted way.
> - I'm interested in both latency and throughput. I want to have good numbers at low load,
>   mid load, high load, overload. I want to know P50, P75, P99, etc.
> - I want performance comparable or exceeding modern high-perf frameworks (tokio etc.), not
>   just old established web servers.
>
> Limits:
>
> - I think we need a hard limit and a soft limit for some things. if we're at 1000 max
>   requests and 1001 arrives, maybe it can return an error response but when it gets to
>   1200 it can stop accepting connections entirely etc.
> - If nobody configures a limit, the expectation is the app will crash from OOMing.
>
> Arenas, pools, heaps: You've got it.
>
> The project isn't just about hello-web. there are a number of showcases planned that use
> audio processing, color processing, and a GPSDO.
>
> The parts I haven't learned into: I likely simply won't lean into them. Instead, I need a
> way to ensure that the same attention to detail I'm able to provive in some areas can be
> provided for by agents, somehow. I would only look deep at them if a specific concern
> needed me to.

Asked what should settle a disagreement between agents in an area the owner doesn't know,
with "measurement first, then what the best existing projects do, and only then come to
you" proposed: "i agree with your #2" (2026-12-22).

## Tried: can an agent write the owner's checklist for an area?

The idea: for an area the owner will not look at, an agent writes the few checks an expert
makes first, and the reviewer applies them. Tested on async code, where the owner's own
list is known (allocation, coroutine size, simple error handling) and was withheld. Three
runs each, 2026-12-22:

| The agent was given | Allocation | Coroutine size | Simple error handling |
|---|---|---|---|
| the area and web search | 0 of 3 | 0 of 3 | 0 of 3 |
| the same, and `INTENT.md` without its async section | 2 of 3 | 0 of 3 | 0 of 3 |

The lists were sound but of another kind: ways the code can break (dangling references,
who joins a spawned coroutine, touching an awaiter after publishing it), where the owner
looks at cost and simplicity. The prompt told agents to leave out what any reviewer would
check, which may have hidden error handling. Not built: such a list would find bugs, which
`adversarial-review` does already, and would pass for the owner's judgment.

## Open questions

- `INTENT.md`: the wording not yet confirmed in conversation.
- Asked and not yet answered: what the owner looks at first in a protocol library or an
  allocator they have never seen. If it matches their async list (where the cost comes
  from, how big it is, whether it is simple to build on), agents may be able to ask the
  owner's own questions in areas the owner will not look at.
- For the lead: the web hosts' default of 32 connections (`web_host::max_connections`)
  against "If nobody configures a limit, the expectation is the app will crash".
- For the lead: `plan/rules.md` ("An idle image holds what it uses, not its peak") and
  decision 0113 (one spare slab, the rest given back) are stricter than the owner's answer
  above, which lets a pool keep its peak, with a free-list limit and shrinking under
  memory pressure as options.
- For the lead: under 0124, what bounds the tables that network traffic fills, such as
  ARP?
- For the lead: how much work on answering a 503 when memory is out (decision 0124 and
  what follows from it) is still wanted, given "not too much effort should be placed on
  this".
- For the lead, since this branch may not edit the roadmap: the back-pressure wording is
  still in decision 0113 and in phases 12g and 12h.

## Log

- 2026-12-22: research, design approved, skill and agent written, backtest run.
- 2026-12-22: the owner: "what goes into INTENT.md? it seems like it's talking about the
  agent's mistakes as much as it is the project's intent?" The file was cut to the
  project's intent; the account of the buffer waits moved here, and `intent-file.md` says
  what stays out.
- 2026-12-22: the owner answered questions on intent. `INTENT.md` became refined
  statements to be confirmed, not a list of quotes, and the rules that required quotes
  changed with it. Another agent makes the mDNS fix.
- 2026-12-22: a closing review of the branch for consistency: one word, "reading", for
  what an agent believes and the owner has not said; `INTENT.md` lost two additions of the
  author's; prose rewrapped. No self-review yet: the branch is not closed.
