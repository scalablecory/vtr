# Self-review: TechEmpower's first five calls, and when_all of a row

- **Date:** 2026-12-29. **Task:** phase 12r, batch 4: `/plaintext`, `/json`, `/db`,
  `/queries` and `/updates` in the shop on vtr, with what they needed of the libraries:
  `when_all` of a vector or span (`coro`) and a standard allocator over an arena
  (`arena`). Branch `techempower`, handed over as 3cff5b81a, merged as 5ec85fbfd.
- **The lead's notes:** no conflict, no repair. After the merge the four named tests
  passed on linux-clang, two of them on windows-clang, `shop_test` under ThreadSanitizer,
  and `hello_web_qemu`. The reader found eleven things in all; six were repaired or
  answered before the merge, five go into the next batch.

## Process

- The five handlers were written first, against a `when_all` that did not exist. That
  showed at once that the results have to come back in a vector with the tasks' own
  allocator, or each handler has a loop of its own for them.
- The first form of the row kept a task's frame until the parent went on. The pool's
  permit is a parameter of such a task, so 20 statements behind 2 connections would have
  waited for each other for good. The reader found it, not I. "What does the task hold,
  and when does it go?" is a question for the first half page of anything that owns
  coroutines.

## Rework

| What | Cause |
|---|---|
| A task's frame goes when the task ends | the question above was not asked |
| A task that is awaited by somebody else during the wait jumps to 0, where a panic is promised | I tried the ways a place changes (destroyed, assigned over), and not each call that a `task` has. The class has four; a table of them is five minutes |
| A mutant lived: counting down before the frame is destroyed | my mutants were of lines, none of the order of two lines. In code that ends coroutines the order is the promise |
| A `static_assert` on `std::vector` failed with MSVC's library alone | the rule to build a new template on windows-clang at its first build; I did so at the end |
| 1.25 KB of `/updates`' frame lives across two waits for nothing | I looked at the frame's size for the library, not for the handler that uses it |

## Inefficiency

- `counting_frames::refuse_after` counts from the call and not from the beginning. Two
  tests passed for the wrong reason until a mutant lived. The name does not say it.
- The component's sets, three presets and `conformance.py` ran once, at the end, and found
  nothing. The two defects that mattered came from a person who wrote programs against
  the header.

## Recommendations

- **Agent file:** a mutation spec for code that ends coroutines or gives leases back has
  an entry that swaps the two steps, beside those that leave one out.
- **Rule (`code.md`, the table of ends):** a row for each public call of the type that
  lies in a place the library borrowed, not only for its destruction.
- **Code:** `refuse_after` in `coro`'s test helpers says in its name or comment that it
  counts from now.
