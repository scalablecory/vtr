# Events limit recovery self-review

Date: 2026-12-19. Task: M5 validation, diagnose the Linux events scenario's
intermittent post-limit 503 in plan/phase-12g-showcase.md.
Branch: codex/m5-events-limit-recovery. Implementation commits: bc894d0b,
209353be. Lead merge: 5eab9494. No merge conflicts or lead code edits.
Main merged through 4b7c285d before this review.

## Process

I should have traced the concrete HTTPS composition before reporting a mechanism.
The first inspection found HTTP serve_with and its counted connection tasks. That
supported the general asynchronous cleanup hypothesis but was not this application's
admission path. The actual Linux HTTPS host calls the common HTTPS server; its
accept_plain checks connection_budget::admit, while run_plain releases the budget
only after its awaited HTTP connection completes. Closing client sockets queues
EOF; it does not order those releases before another accept.

The lead caught a second lifecycle issue before implementation: a successful
greeting probe can itself consume the sole released slot. Closing that probe and
making a fresh fetch could reproduce the same refusal. Retaining its admitted
HTTP/1.1 transport, disabling auto_open and checking socket identity made the
observed admission usable by the single independently checked fetch.

Premerge review caught a budget regression in that solution. The retained socket
still carried the successful admission attempt's shrinking timeout. The correction
sets the live socket timeout to the original fetch helper's 10 seconds; changing
HTTPConnection.timeout alone would not update an existing socket. This should have
been part of the initial transport ownership analysis.

## Inefficiency

The initial generic-server inspection bought less than tracing host_https::serve
directly would have. The first status mutant survived because the failed-fetch
fixture also lacked valid Date and upstream evidence, so other assertions masked
the missing status check. I repaired the fixture to supply those independent facts
and reran the spec. This was useful feedback but avoidable with a failure matrix
before writing the mutant.

The first focused suite had five cases; review and mutation work expanded it to
nine. Writing the transport and timeout transition matrix first would have reduced
these rounds. No whole-tree build was run. ci.sh deps stopped in 2 seconds at the
expected stale generated PLAN.md after the phase tick; I reported this and did not
repeat full discovery or regenerate the lead-owned file.

## Rework

The implementation required the premerge live-socket timeout correction above.
Its proof controls admission's clock so the successful connection starts with
0.5 seconds remaining, then an owned peer delays the fetch response 0.8 seconds.
The corrected real check_fetch caller passes; removing settimeout kills the mutant.
All seven harness mutants were killed after the correction.

Permanent admission refusal uses a separate deterministic clock advanced by the
observer's polling delay, asserting exactly five requests for its configured
deadline. This avoids a wall-clock request-count assertion. Owned loopback peers
use shutdown, server_close and a bounded thread join. The delayed response is a
controlled peer behavior, not an unconditional harness delay. Connection: close
after the greeting is rejected rather than silently treated as retained admission.

## The work product

The change stays in the Python harness, with no runtime workaround. It preserves
the six-held-client limit refusal, HTTPS reserve and single real upstream fetch,
including Date, family, DNS and shutdown assertions. The fixture explicitly holds
cleanup pending for a controlled number of accepts and demonstrates the old first
fetch receiving 503. It tests the observer and actual fetch caller separately.

Final worker fixtures passed nine cases in 1.247 seconds; seven mutants were killed.
The lead reports merged-tree deps passed in 96 seconds and named events IPv4/IPv6
tests passed on GCC in 1.1/1.7 seconds and Clang in 1.1/1.6 seconds. Full outer is
explicitly pending after this validation batch; this review does not claim it passed.

## Scripts and tools

No new script is justified by this small change. Existing check.py named-target
selection kept both compiler builds narrow, and mutate.py exposed the redundant
status fixture. A possible check.py diagnostic enhancement would print the selected
composition source beside a named scenario, but maintaining that mapping may cost
more than reading the scenario's CMake registration and host entry point.

## Instructions

The brief's instruction, "closing client sockets does not by itself establish server
cleanup," correctly identified the lifecycle boundary without prescribing a sleep.
The initial evidence plan should also have named the observer's acquired slot and
the retained transport's timeout as resources whose ownership must be traced.
The worker rule, "Before implementation, review a concrete caller," was applicable;
my first generic serve_with inspection did not fully satisfy its intent.

## Recommendations

- Agent: trace the concrete composition's admission and release functions before
  reporting the cause, even when a nearby generic server has equivalent behavior.
- Prompt: for an admission observer, ask which resource the observer consumes and
  what event permits the following operation to use that resource.
- Code: when retaining a transport across phases, explicitly assign each phase's
  I/O budget on the live transport and test a nearly exhausted preceding budget.
- Agent: design mutant fixtures so every other independent assertion passes;
  status, Date and upstream evidence should each be capable of failing alone.

These are recommendations only; no instruction or runtime changes accompany this
review.
