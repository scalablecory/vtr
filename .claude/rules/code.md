---
paths:
  - "**/*.hpp"
  - "**/*.cpp"
  - "**/*.h"
  - "**/*.c"
---

# Source code

The invariants in `CLAUDE.md` (dependency direction, pay-for-use, ownership, freestanding,
failures are not timeouts, floating point) apply to every line here and are not repeated.
Public headers have their own rule file (`headers.md`), tests theirs (`tests.md`), drivers
theirs (`drivers.md`), protocols theirs (`protocols.md`).

## Correctness rules reviews keep catching

Advice: no check finds these; fresh reviews did (2026-12-09 and since).

- No allocation, exceptions, RTTI or hosted static initialization in portable code.
  Errors are `io::result` / `std::expected`.
- Generic over the I/O concepts (`io::datagram_socket`, `io::byte_stream`,
  `io::timer_service`), not over concrete backends.
- Anything that holds a buffer across `co_await` owns it (a lease); it does not borrow it.
- A retry loop that "returns nullopt on timeout or error" and then loops is a spin: it
  suspends on the error too. Drops are counted.
- Another core cancels a timer through a cancel source or a posted message, never by
  disarming it (decision 0093).
- Coroutines on a per-request or per-packet path take a frame resource
  (`std::allocator_arg`, `coro/frame.hpp`) from the composition, or the README states the
  frames per operation and where they come from.
- Sequence, window and counter arithmetic is checked at the limit of its type (clamp
  cwnd; wrap sequence numbers through the comparison helpers).

## Comments

A comment states what the code does now. When behaviour changes, fix the header
comment, the README and the matrix row in the same commit.

## Names

Before naming a public type, run `tools/check.py list NAME`.

## Outputs

(Phase 13h's C3 writes this section.)

## Constants and limits

(Phase 13h's C3 writes this section.)

## File and function size

The rule is in `plan/rules.md` ("Library obligations"); `tools/check.py lint` warns on a
file or function over it. Split along the file's seams; don't raise an exception entry.
