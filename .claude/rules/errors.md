---
paths:
  - "**/*.hpp"
  - "**/*.cpp"
---

# Errors: what throws, and how

Decision 0096 is the why: its item 4 decides what throws and what stays a value, items 11
to 17 the conventions this file says how to follow. The types are in
`libraries/core/core/include/vtr/core/failure.hpp`. Advice, unless a line names its
check.

## Classify first

Every failure and outcome is classified by item 4's ordered test, the first that holds:
a broken invariant panics (`VTR_ASSERT`, but once behind a loop over a fixed array and not
in it: Clang unrolls the loop, with a panic for each turn); an outcome the caller's control flow handles,
input a peer can send at line rate, a configured limit or a full queue (answered at once,
never waited out) and cancellation are values; everything else throws one of the eight
kinds. Memory running out is not classified here (decision 0295). Where the choice is not
obvious, the comment says which class it is and why. The example, from the end of the
handler-boundary paragraph of `libraries/net/http/include/vtr/http/server.hpp`'s header
comment:

```cpp
// A request the parser refuses is a value, not a throw (item 4.3: a client sends one per
// request, so a throw would let it choose how often the server pays for one).
```

Before a value gets a new cause, list who hears it and what each of them does to *others*:
two causes with different remedies are two values (a full card holds back every sender, one
unknown neighbor must not).

A part of a library that images link separately has its own error domain: a domain's
texts are linked whole, so one shared domain makes every image pay for every part's texts.

## Throwing

- Library code throws only through `vtr::raise<Kind>(code)`: `raise<vtr::state_conflict>(
  vtr::errc::closed)`, or with the library's own code, `raise<vtr::out_of_space>(
  fat::error::volume_full)`. A bare `throw` is for tests; `throw;` only at a conversion
  boundary (below). Never derive an exception type.
- A library with its own codes declares, beside its `enum class error`, one
  `inline constexpr vtr::error_domain` (a name and a `describe` returning static
  strings) and the two functions `raise` and `failure::is` find by argument-dependent
  lookup: `constexpr const vtr::error_domain& domain_of(error) noexcept` and
  `constexpr vtr::errc to_errc(error) noexcept`. A test checks each value's `errc`, its
  kind and its description (`libraries/core/core/tests/core_failure_test.cpp`, `demo`).
- A handler matches a library's code by kind, then value:
  `catch (const vtr::state_conflict& e) { if (e.is(fat::error::exists)) ... }`.
- Besides vtr's kinds, library code lets through only its callees' and callbacks'
  exceptions (and no `.value()`: `code.md`).
- An exception holds no lease, string or pointer into a frame or arena (`failure_kind`
  checks the vtr kinds). It may outlive the arena of the code that threw it.

## Signatures (item 12)

One signature per operation; its return type carries only its values, and every
failure throws. The plain name throws (`open`, `read`); there is no `_or_throw` and no
second, non-throwing form. `try_` means only the non-blocking form whose "no" is a full
queue or ring (`try_push`), never memory. Outcomes are `std::optional<T>`, an outcome enum, `bool` for
a cancelable wait, `std::expected<T, O>` with `O` holding outcomes only, or
`io::completion<T>` for a buffer-owning I/O operation. A function whose purpose is to find
returns `std::optional`; one that acts on its target throws `state_conflict`
(`not_found`). A finished form (decision 0261) may have two overloads that differ in the
token alone: with one it returns `std::optional<T>`, empty when it was stopped, and
without one `T`. Until a library is converted (phase 13j's E9), its `io::result` and
`std::expected` failures stay as they are: convert a library whole, not one call.

## Documenting (items 13 and 14)

- A public function that can throw ends its comment with `Throws:`, kind by kind with
  codes and condition, then the values it returns instead: "Throws: `state_conflict`
  (`exists`) when `exclusive` and the path exists; `io_failure` from the device. A
  missing path is `std::nullopt`." One that passes a callee's or a stream's exceptions
  through says so ("and what the stream throws"). A `noexcept` function has none.
- The README's `### Errors`, under "Ownership, cancellation, allocation", gives per
  throwing operation the kinds and the values, the guarantee after a throw (strong,
  basic, or broken: then only `close()` and destruction), effects already outside the
  object (bytes sent, blocks written), that held leases go back during unwinding, what the
  destructor does instead of I/O, the inputs that stay values and why, and the
  library's conversion boundaries.

## `noexcept` (item 15)

- Required: interrupt handlers, completion and timer callbacks, the executor loop and
  what an ISR calls (13j's D23 checks the concepts that take them), destructors, moves,
  `swap`, `close()`, `abort()`, an awaiter's `await_ready` and `await_suspend`, a
  promise's `unhandled_exception` and `final_suspend`, a clock's `now()`, and a hook the
  library calls from inside a `catch` (`on_failure`).
- Expected: a function that only returns values and calls nothing that throws or
  allocates from the heap: a line-rate parser, a predicate, a data-plane `process`, an
  accessor.
- Forbidden on anything else that calls code that may throw: a throw through it
  terminates. In a template over a concept whose implementations differ, use a
  conditional `noexcept`.
- A helper called inside a `noexcept` `await_suspend` or completion path returns the
  code, and the awaiter raises it in `await_resume` (`raise_failures`), as `block.hpp`'s
  `check_block_*` do.

## Coroutines (item 16)

- No `co_await` inside a handler. Record the failure, leave the `catch`, then suspend
  or write; a retry loop suspends after every failure (`io::pause_until`), so an error is
  never a spin:

  ```cpp
  bool failed = false;
  try {
    co_await step();
  } catch (const vtr::failure&) {
    ++stats.failures;
    failed = true;
  }
  if (failed)
    co_await io::pause_until(timers, timers.now() + backoff, stop);
  ```

- A service loop (accept, `run`, a connection) catches `vtr::failure` at its top,
  counts it and suspends before retrying: what escapes a detached task panics unless its
  starter's `detached_hook::on_failure` takes it. A demo, simulation or test task that
  drives a device or stream directly is such a loop too: it catches what it drives, or
  a device failure panics from it (`platforms/aarch64-kernel/demo/catching.hpp` and the
  web-app twin's `sim/host.hpp` are such catches).
- Cancellation is a value (`canceled` in the completion), never thrown.
- Nothing is thrown across cores: a cross-core request completes with a value (`errc`
  and detail) and the requester may raise the same kind.

## Conversion boundaries (item 17)

`catch (...)` and `throw;` belong only at: a sans-I/O protocol core whose failure still
produces output (one `try` at the entry turns the failure into the step; the driver
sends the output, then raises the same failure), a cross-core completion, a fuzz entry
(it catches exactly the kinds its entry documents), the HTTP server's handler boundary
(item 19), a detached task's top (which panics), an answer given to a waiting task (its
await throws the failure: `coro/callback.hpp`), and tests. Each is named in its README.
A handler in library code does no I/O and calls nothing that throws.

A part that only makes something faster or sooner (a watch beside a regular look, a cache)
does not make the constructor or the call fail: without it the slower way goes on, and an
accessor says so (`dns-windows`' `watching()`).

What takes a waiter off a list does nothing after it that can throw, or makes the failure
that waiter's outcome: a waiter that is on no list waits for ever.

## Where an exception lies in an image

A core's first exception lies in a static slot. Further ones, and any over 64 bytes, take
memory from the page heap, as many as it has room for; when it has none, three more slots
are there, for a `bad_alloc` before all. Only a throw that finds neither panics (decision
0257 item 18). An `exception_ptr` (a stored task failure, a `task_scope`'s first) keeps
its exception until released. So library code still keeps none across a suspension: a
boundary catches, records what it needs as values, and lets the exception go before it
suspends. A thousand waiting tasks then hold no memory for their failures, and the slots
are free when memory is out.

## Causes (decision 0107 item 8)

- Only an application, or a conversion boundary in an application, wraps an exception
  in another (`std::throw_with_nested(app_error{})` in a handler); library code never
  does: it raises one exception per failure, and its callers see the kind and code it
  documents. A nest holds an exception per level for as long as the outermost lives
  (naming each cause, `throw_trace::print`, `cause_of` or the error page, takes none).
- The wrapper is the application's own class, not final. vtr's failure kinds are final,
  so `std::throw_with_nested(vtr::state_conflict(...))` throws the kind alone and
  silently drops the cause (`throw_trace_causes_test` shows it). Never wrap with a kind.

## Tests

- A test of a throw path calls the throwing code through a `volatile` function pointer
  (`.claude/rules/tests.md`), and checks the kind, the code, and the state the README's
  guarantee promises after it (the lease back in its pool, the object usable or broken).
- When a value becomes a throw, audit every path that produces each code now thrown, not
  only the paths you changed.
