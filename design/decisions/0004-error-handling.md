# 0004: Error handling and exception policy

- Status: superseded by [0096](0096-exceptions-and-rtti.md)
- Date: 2026-12-06
- Phase: 0
- Governs: `cmake/vtr.cmake`, `libraries/core/core/`, `libraries/io/async-io/`

## Context
Freestanding profiles have no exceptions or RTTI. Errors must be explicit and cheap.

## Alternatives
- `std::expected<T, E>`: standard, available in libstdc++ 14 freestanding headers (verified
  2026-12-06, see 0006), no allocation.
- A project result type: duplicates `std::expected`.
- Error codes with out-parameters: worse ergonomics, easy to ignore.

## Decision
- Operational failures use `std::expected<T, E>` where `E` is a small enum per domain
  (`vtr::io::error` for I/O, library-local enums elsewhere). `vtr::io::result<T>` is the
  alias for I/O results.
- Library code never throws and builds with `-fno-exceptions -fno-rtti` in every profile.
  Hosted applications may enable exceptions in their own code; library calls never
  propagate them.
- Programming errors (broken invariants, misuse of an API) go through `VTR_ASSERT` /
  `vtr::panic`, which never returns. Hosted builds print and abort; native builds call the
  platform's panic handler (serial message, then QEMU exit or halt).
- Resource exhaustion is an operational error (`io::error::no_buffer_space`,
  pool `try_acquire` returning empty), not a panic, except coroutine-frame allocation
  failure, which is fatal (see 0013).

## Consequences
Every hosted test build also uses `-fno-exceptions` so library code cannot silently start
depending on exceptions.
