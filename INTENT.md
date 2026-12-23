# What vtr is meant to be

The owner's intent for the project. Text in quotation marks is the owner's own; the rest is
a summary by an agent. Rules and scope are elsewhere (`plan/rules.md`, `PLAN.md`).

*Drafted 2026-12-22; the owner has not reviewed it yet.*

## What this is for

Systems libraries written from scratch, each good enough to be chosen on its own: the HTTP
stack should compete on Linux with io_uring, for people who never boot an image. The same
libraries compose into an application that boots with no operating system under it. It is
also an experiment in building something large and complex with agents. (From `README.md`
and `design/architecture.md`, "Vision".)

## In their words

**It scales to the machine it is on**
- "pools shouldn't really grow up to any ceiling, they should be essentially unlimited
  until the system runs out of memory" (2026-12-15, `plan/phase-13i-general-heap.md`)
- "16,384 connections is very small for a modern server. We must support any number of
  connections with a runtime configured limit" (2026-12-16, `plan/rules.md`)
- "TCP connection tables must be at runtime. A raspberry pi image is expected to discover
  the RAM available and fill it" (2026-12-16, `plan/phase-12h-showcase-performance.md`)
- "we should generally not be buffering content unbounded, but processing it
  streaming-wise" (2026-12-16, `plan/rules.md`)

**One way to build on it, at full speed**
- "i want the I/O concepts in this project to be general, so that things built on top can
  be built in just one way. but, i want them to extract maximum performance and not pay
  for what they don't need" (2026-12-11, `plan/adhoc/gap-review.md`)
- "bumping a pointer is too cheap to introduce extra overhead. the inlining potential is
  too great to miss out on" (2026-12-16, on arenas, `plan/rules.md`)
- "the Arena is specified by the caller, so the caller can control the ultimate lifetime
  of things" (2026-12-13, `plan/done/phase-13h-workability.md`)

**Better than what exists, and proven against it**
- "think outside the box. what is a truly best-in-class API for this. it doesn't need to
  look like an existing API, even the APIs that already exist in the project, but it
  should learn from them" (2026-12-11, on streams, `plan/adhoc/gap-review.md`)
- "we should have things tested against real peers like curl" (2026-12-11, `plan/rules.md`)

**Clear to the person using it**
- "make it more clearly report the new 'total list of advertised addresses'" (2026-12-15,
  on a log line, `plan/phase-12g-showcase.md`)
- "the example in hello-web would ideally show more of the 'user's stack' to make it very
  clear how the stack trace is helping" (2026-12-16, `plan/phase-12g-showcase.md`)

## When goals conflict

- **Scale over compile-time sizes:** see the first group above.
- **Speed and simplicity both, for arenas:** neither type-erased nor a template. "an arena
  should be a single type" whose "fast path is 100% inlinable while its slow path
  (allocating a new page) is in a .cpp, ideally" (2026-12-16, `plan/rules.md`).

## Turned down

- A share of memory as the default limit: "that is entirely unscalable with regard to
  balancing the entire system" (2026-12-16, `plan/rules.md`).
- Waiting for a free buffer, slot or frame: resources grow, and running out of memory is
  answered at once (2026-12-21, decision 0124; no quote on record).
- Response fields declared on the route: "based on handler, not part of routing. It is
  response, not request" (2026-12-17, `plan/phase-12d-application-libraries.md`).
- A type-erased allocator as the normal path: "i would not expect a type-erased allocator to
  be used except through a PMR adapter" (2026-12-09,
  `design/decisions/0040-allocator-family-and-frame-allocation.md`).
- Error-page screenshots in the READMEs, until the page had both: it "isn't really
  impressive yet without the demangling and async stack traces" (2026-12-15,
  `plan/phase-12g-showcase.md`).

## Guesses to confirm

Not the owner's words. Each may prompt a question and never settles one.

- When something exists only to cope with a limit, the owner would rather the limit went.
- hello-web is the project's face: it should impress someone seeing it for the first time.
- When growth and paying nothing for unused features conflict, growth wins.
