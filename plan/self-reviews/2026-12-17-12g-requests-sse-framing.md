# Self-review: requests by version and status, and SSE's framing (12g part (i), 12d)

- Date: 2026-12-17. Task: 12g (i)'s requests by HTTP version and status class, 12d's
  server-sent events, then the live log view. Branch `worktree-agent-ade5672089bb597ab`,
  last commit `e15e3fbb`. The lead merged it on main and reran QEMU on both arches
  before pushing; no other merge notes.
- Landed: step 1 in full; step 2 as decision 0117 (proposed) plus its framing
  (`event_format.hpp`). Not built: 0117 items 1 to 3, 5 and 6, and step 3.

## Process

- The previous worker's plan note named the exact shape (a counting `Events` through
  `logged_handler`), so step 1 took one design pass and one build per host. Reading the
  three hosts' `served_handler` wiring before writing the header kept the change to a few
  lines per host.
- I read `http`'s handler kinds only after step 1. They show that SSE needs a
  per-request choice in both `http` and `http2`, which is a multi-library change. Had I
  read `server.hpp`'s header comment first, I could have told the lead at the start that
  step 2 would not fit the token budget, rather than finding out halfway.

## Inefficiency

- The 12 mutation entries took about 17 minutes, three of them against
  `hello_web_qemu` or `hello_web_linux`. One entry was invalid: renaming a member pointer
  inside `json::fields` breaks a `constexpr` check. One more run was needed.
- `check.py lint --fix --format-only` aligned a trailing comment on a neighbouring line,
  which made an existing mutation entry stale (`--check-spec` caught it). The `"mdns"`
  entry went stale the same way when a reflow split its line.
- The first web gate failed on deps: the decision index went stale when I added 0117.
  The rerun of the failed steps, then the whole gate, cost about 3 minutes.

## Rework

- `CHECK_NE` does not exist in the harness; one twin build failed (47 s).
- `-Wmissing-designated-field-initializers` (clang) rejected `server_event{.data = ...}`
  until the members had `{}` initializers; one build.
- A mutant writing `false && ...` left `is_id` unused under GCC's `-Werror`; the
  `(void)is_id, false` form from `tests.md` was the right one from the start.

## The work product

- `request_counter<void>` duplicates the counting body of the forwarding one. A base
  class holding `request_counts` would share it; the code is small, so it is not worth
  doing now.
- `served_events()` overloads, taking the counter or the events pointer, keep the three
  hosts symmetric, but each host still names `request_counter_for` and
  `served_events_for` separately. A single alias pair returning both would read better.
- `event_format.hpp` stands alone and is not yet used by any route. Its API (size, then
  format into a span) fits `response_stream::write(std::span)`, but it may change once
  `event_writer` exists.

## Scripts and tools

- `mutate.py` could reject at spec-check time a mutant that renames a `json::fields`
  member pointer to a different type. A `--compile` pass already reports it; running
  that before the oracles would have saved the wait.
- `check.py gate` could run `indexes.py check` before the build steps: a stale index
  fails in seconds, not after tidy.

## Instructions

- The brief's step 2 ("Server-sent events in `web`") does not say that the servers
  choose a handler kind per type. A line in the plan item naming that constraint would
  have sized the step correctly.

## Recommendations

- plan: 12d's SSE item states that it needs a per-request handler kind in `http` and
  `http2` (decision 0117 item 1), and sizes it as its own worker task.
- script: `check.py gate` checks the generated indexes first.
- rule (tests): a mutation of a `json::fields` entry renames the key string, not the
  member pointer.
