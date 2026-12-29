# Phase 12m: the detail of its long items

Moved word for word from [the plan](../phase-12m-apis-from-examples.md).

## executor (guide)

`executor` ([guide](../../libraries/io/executor/USAGE.md)): a program is its tasks, and
starting, ending and limiting them takes a line each. Target example:
examples/executor_shop.cpp. That of decision 0252 became the guide's own programs:
`executor_launch.cpp`, `executor_limit.cpp`, `executor_beacon.cpp`,
`executor_engines.cpp` and this one, over real sockets.
- `if (!m.init()) {` breaks 1: wanted a ring that throws when the kernel gives none,
  so that `exec::run(m, town);` is all. `hal/linux/uring` is the Linux lead's.
- `if (!sent.status)` breaks 2: each step on a socket is followed by a question
  whether it was stopped. Wanted a way to say once that a stopped step ends the whole
  question.
- `static paged_buffer_pool<> buffers(256);` breaks 1: wanted
  `co_await stream->write("a lamp?", stop);`, with no pool and no copy of the
  program's own.
- `const auto [counted, percent] = co_await when_all(count_down(ex), fill_tank(ex));`
  breaks 2: a task that returns nothing has a place in the results, and needs a name.
  Wanted the results of those that have one (against it: the place of a result would
  no longer be that of its task).
- "Waiting for a signal, such as Ctrl-C" breaks 4: wanted
  `co_await exec::interrupted(ex)`, beside the service in a `when_any` (found by the
  second reader, 2026-12-25).
- Holds 3: the same tasks run on Linux, on Windows, in an image and in a test; only
  the machine under them changes.
- Holds 4: time limits, races, scopes and services on one thread, with no allocation
  after a task's start, and no lock.
- Holds 5: no example reaches inside the library or works around a defect.
- Held by the release check: `vtr/exec/event_loop.hpp loop_config`.
- Held by the release check: `tests/timer_owner_test.cpp`.

## gheap (guide)

`gheap` ([guide](../../libraries/core/gheap/USAGE.md)): what it has from the system is
one number, a heap over one's own memory is one line, and Windows has a ready heap
(decision 0256 items 24 to 26). What is left is the memory that a few small blocks
keep.
Target example: examples/gheap_cache.cpp.
- "Small blocks that stay cost more" breaks 4: wanted a bound that sees the bytes in
  use and a `give_back()` that returns the 4 KiB pages on which nothing is left. The
  question for its design (batch 13a, 2026-12-24): what should bound the memory kept
  when a few small blocks stay? One in a hundred of 200,000 blocks of 100 to 1,999
  bytes stays (examples/gheap_linux_frugal.cpp of `gheap-linux`): 1.9 MiB of blocks
  keep 198 of 228 MiB, and 103 after `give_back()`; glibc keeps 12 to 15 after
  `malloc_trim(0)`. Decision 0205's item 10 holds as written, because it counts
  pages and not bytes. The blocks that stay lie on 1,534 pages of 64 KiB (95 MiB),
  each of which is in use, and that allows as many free ones again. Items 11 and 19
  say how pages go back and at what cost a call, and do not see inside a page. Two
  parts, each to be measured first: count the bytes in use in the bound, which would
  keep some 111 MiB here and return pages sooner in a load that swings; and let
  `give_back()` return the 4 KiB pages inside a page on which every block is free (the
  blocks that stay touch 2,243 of them, 9 MiB), whose free list then has to be
  rebuilt, since it lies in the free blocks.
- Holds 1: allocating, freeing and giving back are one call each, with no object to
  make or pass, and the ready heaps need no setting up.
- Holds 2: a container without memory throws `std::bad_alloc`, and `footprint()` is
  what the heap has now.
- Holds 3: any pages and any source of entropy make a heap in one line.
- Holds 5: no example reaches inside the library or works around a defect.

## Shared: one call for the end of a program that prints, vtr::end_of_output in <vtr/core/output.hpp> (2026-12-26, from 12l's examples; the PC's lead chose form A below: what main returns stands in main)

Shared: one call for the end of a program that prints, `vtr::end_of_output` in
`<vtr/core/output.hpp>` (2026-12-26, from 12l's examples; the PC's lead chose form A
below: what `main` returns stands in `main`).

The user is somebody who writes a command-line program and types `> sum.txt` behind
it. When the disk is full, `printf` and `main`'s `return 0` both say that all went
well. The examples had lines like these:

```cpp
if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
  return std::perror("the sum cannot be written"), 1;
return good ? 0 : 1;
```

That was also not quite right. When a flush in the middle of the program has failed,
the one at the end returns 0; and with an unbuffered output it always does. Only
`std::ferror(stdout)` still knows. A person should not have to know that.
- **A, taken: what `main` returns.** One line in place of three, in the same
  place, and it says what it does:

  ```cpp
  return vtr::end_of_output(good ? 0 : 1);        // charconv_first
  return vtr::end_of_output();                    // nmea_where, which returned nothing
  return vtr::end_of_output(same ? 0 : 1, 2);     // crypto_first: 1 is "not the same",
                                                  // so lost output has to be 2
  ```

  It flushes, asks `ferror` too, writes "the output cannot be written: No space left
  on device" to stderr, or "some of the output could not be written" when the reason
  is no longer known, and returns the second number (1 unless given) in place of
  the first. It does nothing for a `return 0` further up, nor for `std::exit`.
- **B: a guard, `main`'s first line.** `vtr::fail_on_lost_output();`, or with `(2)`.
  Every way out is covered, `std::exit` too, and nobody can forget one. But it works
  from `std::atexit`: the status that `main` returns is no longer the program's,
  which a reader of `main` does not see; a handler cannot change the status but with
  `_Exit`, so what would run after it does not run. For a program with many ways to
  succeed.
- **C: nothing in `main`;** including the header is enough, by a static object. The
  shortest guide, and the wrong one: an include with an effect, a global initializer
  that strict pay-for-use forbids, no way to say `crypto_first`'s 2 (it gave 1), and
  it is gone without a word when somebody tidies the include away.
- Tried: the three examples in all three forms, with GCC and Clang into `/dev/full`,
  and on Windows with a standard output that cannot be written (`charconv_first` and
  `crypto_first`; `nmea_where` is not built there). Each returned 0 when all was
  well and failed with the reason when not. Windows says "Bad file descriptor" in
  that trial; a disk that is really full was not tried there. `crypto_first` for
  Windows grew by 28 KB, `charconv_first` by 0.5 to 1.
- What others do. Python flushes at its end, reports the error and exits with 120
  (B, in the runtime); perl does the same with 1; `echo`, `awk` and `sort` fail with
  a message, GNU's by `atexit(close_stdout)` (B). These were run. Known but not run
  here: Rust's `println!` panics at the failed write, and Go's `fmt.Println` returns
  an error that hardly anybody reads, so a Go program is silent as in C.
- A program that a person copies needs the header with it, as it needs the other
  `vtr` headers that it includes. `acpi` and `devicetree` stand without `core`, so
  their examples link a second library for this line, and their guides say so.
- A header with an inline function and no source, though the lead's brief had one:
  `core` is header-only, and a source would make it an archive that every component
  links. No other header includes it.

## Shared: the errors of a small library say what happened

Shared: the errors of a small library say what happened. Several components give an
`enum class error` and no text, so each program writes the same `switch`. Components
whose guides show it cite this item instead of asking for it alone: `wav`
([guide](../../libraries/media/wav/USAGE.md)), `audio-sample`
([guide](../../libraries/media/audio-sample/USAGE.md)), `serial-bus`'s
`device_error`, by way of `ti` ([guide](../../hal/ti/USAGE.md)), the buses of batch 10:
`serial-bus`, `i2c`, `spi`, `i2s`, `gpio`, `pwm` and `adc`, and `virtio`
([guide](../../hal/virtio/USAGE.md)). `uefi`'s three `describe`s differ in what they
return. Wanted:
`describe(error)` beside each `enum class error`, the function that a decision 0096
domain has already (`.claude/rules/errors.md`, "Throwing"), linked only when it is
called.
- The form, the same everywhere:
  `[[nodiscard]] constexpr const char* describe(error why) noexcept`, directly below
  its enumeration, in the same header and namespace, so that `describe(x.error())` is
  found by its argument. It returns a static text that ends in 0, never a null
  pointer: `printf` and an `error_domain` take it as it is, so when 13j's E9 makes the
  errors throw, the domain calls the same function. A `switch` with a case for each
  value and no `default`, so that a new value without a text is a compiler warning
  (an error here), and "unknown error" after it. A value that means that nothing went
  wrong ("none", "ok") has the text "no error".
- The words: for the person who runs the program. What happened, then, if it is
  known, what to look at: "nobody answers at this address: check the wiring and the
  address pins". A cause that is not certain is asked or offered, not stated. One line
  without a full stop, no component's name in front (the caller knows whom it asked),
  no name of a register or of a value of the enumeration.
- The cost: nothing until it is called. In an object file that includes the header and
  handles the error without the call there is neither the function nor a text
  (clang 20 and GCC 14, `-O0`, `-Og` and `-O2`).
- The test, in the component's own: each value has a text of its own, and a value
  outside the enumeration gives "unknown error".
