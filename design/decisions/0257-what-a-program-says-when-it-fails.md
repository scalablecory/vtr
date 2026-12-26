# 0257: What a program says when it fails

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-25, but for
  item 9, which is not built; the PC's lead changed items 7, 9 and 14 and asked for
  another design of 18 and 19)
- Date: 2026-12-25
- Phase: 12m
- Governs: `libraries/core/throw-trace/`, `libraries/core/unwind/`,
  `libraries/core/cxxabi/`, `libraries/core/coro/`, `hal/linux/throw-trace-linux/`,
  `hal/windows/throw-trace-windows/`, `tools/image-builder/trace_names.py`, `cmake/`,
  `CMakeLists.txt`, `tests/freestanding/`, `platforms/uefi-common/src/`,
  `platforms/x86_64-uefi/`, `platforms/aarch64-uefi/`, `platforms/aarch64-kernel/`,
  `platforms/riscv32-virt/`, `platforms/mps2-an505/`, `hal/x86_64/`, `hal/aarch64/`,
  `hal/riscv/`, `tools/footprint/unwind_exempt.json`,
  `libraries/core/core/`

## Context

A program with throw-trace knows where each exception was thrown, but has to print it by
itself: a header of 49 lines on Linux, DbgHelp's calls on Windows, about 30 lines for a
backtrace in an image. A backtrace from
an interrupt handler ends at the interrupt. An image has no `std::runtime_error`, and
learns only when it throws that an exception is too large. Phase 12m asks for the API
under which the wanted program can be written (the owner, 2026-12-23: "improving the APIs
itself from the perspetive of a shippable highly concise and understandable example").

Bounds: strict pay-for-use; 0096 (what throws), 0105 and 0107 (what a trace holds), 0124
(memory that is out is answered at once), 0205 (the heap) and 0230 stand. hello-web's
calls, its error page and its log stay as they are.

The calls are Claude's. The owner has not asked for them one by one. Every number below
comes from a probe on this design ("What was tried"); a number that is an estimate says
so.

### The target programs

Five were written before the API, and kept off main until they compiled. They are now the
usage guides' programs: `throw_trace_example.cpp` (the bakery), `interpose_example.cpp`
(an own C++ library), `throw_trace_windows_first.cpp`, `guides_panic_demo.cpp` (the coffee
machine's empty tank, which crashes: the target asked for a timer's interrupt, and the HAL
has no call for "in 100 ms") and `cxxabi_image.cpp` (a coffee machine's failures).

## What the reader sees

`throw_trace_example`, optimized, Clang 20 on Linux. The compiler made one function of
several; the lines name them all.

```
std::invalid_argument: stod
  #0 0x7af7f58a9277 (libstdc++.so.6+0xa9277)
  #1 __gnu_cxx::__stoa<...>(...) at string_conversions.h:85
  #2 std::__cxx11::stod(...) at basic_string.h:4200
  #3 add_up(...) at throw_trace_example.cpp:10
  #4 main at throw_trace_example.cpp:17
  #5 0x7af7f542a1ca (libc.so.6+0x2a1ca)
  #6 0x7af7f542a28b (libc.so.6+0x2a28b)
  #7 _start
```

The same from tasks: after the machine's frames, the tasks that waited, by name.

```
  #3 price_of(...) at throw_trace_awaited.cpp:22
  #4 std::__n4861::coroutine_handle<...>::resume() const at coroutine:137
  #5 main at throw_trace_awaited.cpp:45
  ...
  task price_of(...)
  task bill()
  task order_page()
```

A crash in an image prints addresses and the image's build id, as before. `symbolize.py`
names them; the callers of the function that failed are new (item 15).

```
  #4 0xe881309    vtr_isr_call
  #5 0xe87502e (interrupted)    make_coffee(tank const*) at .../guides_panic_demo.cpp:18;
       inlined into vtr::platform::app_main() at .../guides_panic_demo.cpp:28
  #6 0xe8787f9    (anonymous namespace)::run_on_main_stack(...) at .../entry.cpp:162
  #7 0xe877f6c    efi_main at .../entry.cpp:229
```

| Case | What is printed |
|---|---|
| No debug information, or an image without lines | `#3 add_up(...)`, from the name table |
| No name table either | `#3 0x4011d6`, and once, before the first of these, `image: build ID at 0x400000`, which `symbolize.py` reads |
| A shared library's function | `#0 0x7ffff7ca9277 (libstdc++.so.6+0xa9277)` |
| More than 16 frames | `(and their callers: a trace holds 16)` |
| More than 16 waiting tasks | `(and the tasks that wait for these)` |
| No `std::exception` | its type alone, `bakery::closed`, then its frames |
| A cause (`std::throw_with_nested`) | `caused by TYPE: TEXT` and its frames; after 8, `(and more causes)` |
| A copy, or one never thrown | `(no trace)`, and nothing of another throw's |
| Traces were dropped earlier, for want of memory | `(no trace; 3 throws had no memory for theirs)`, as this may be one |
| A null `exception_ptr` | `no C++ exception` |
| `what()` with several lines | the further lines indented under the first |
| `what()` with other control bytes, or over 1 KB | the bytes as `\x1b`; cut, with `...` |
| `what()` returns null | `(no text)` |

A text from outside can therefore print neither a false frame nor a terminal's commands.

## Decision

### throw-trace

1. **`print`**, in a header of its own, print.hpp: `print(const std::exception&)` and
   `print(const std::exception_ptr&)`, both `noexcept`, to standard error or the board's
   console. The second is for `catch (...)`, with `std::current_exception()`, and for an
   exception kept until later. The same calls in an image, on Linux and on Windows.
2. **`print(e, line)`** hands each line, without its newline, to a callable that takes a
   `std::string_view`. It need not be `noexcept`: what it throws ends the printing and
   goes no further, since a log that fails must not replace the failure it was to report.
   (The first sketch demanded `noexcept`. The first sink that anybody writes did not
   compile.)
3. **What it promises.** On Linux and in an image it takes no heap and no exception slot,
   so it works for `std::bad_alloc` and with every slot taken. A line is one write; no
   lock is held across the callable, so a callable that prints does not hang. Not from a
   signal or interrupt handler. On Windows DbgHelp takes memory: where it fails, the line
   has the module and the offset. In an image it returns when the console has taken the
   text, and nothing else on that core runs meanwhile, so a request path takes the
   callable form.
4. **`print_uncaught()`**: from then on, an exception that ends the program is printed
   first, then the program ends as before. It covers what nobody catches, what leaves a
   `noexcept` function and what leaves a detached task. The heading is "terminate, with
   this exception:", because `terminate` in a handler (a `std::thread` nobody joined) has
   a current exception that is not its reason. A handler set earlier runs afterwards; one
   set later replaces it, and a second call puts it back. On Windows each thread has its
   own terminate handler. A callback at thread start sets it, so threads started after the
   call are covered. Microsoft's runtime also names no current exception when one ends the
   program on its way to a handler, in a `noexcept` function below it: the capture keeps
   the throw that is on its way, and that is printed.
5. **A detached task's panic has its trace** when `print_uncaught()` is called.
   `escaped_detached` in `libraries/core/coro/include/vtr/coro/detached.hpp` becomes a
   weak definition in the same header, which the printer's own replaces at link time; the
   panic's message stays. On Windows, where a weak function in a header does not link, a
   pointer that is null until the call stands in: 8 bytes and one test, in the cold
   function. In an image `std::terminate` is weak in the same way.
6. **`find(const std::exception_ptr&)`** beside today's `find`. libstdc++ answers through
   the type information's own conversion, without a rethrow, so no slot is taken; `print`
   finds a cause the same way.
7. **File and line come from a table written by the build.** `trace_names.py` adds to the
   name table, for each call in the program, its file, its line and the functions inlined
   there. The process reads that table, never DWARF or a PDB of its own: the reader checks
   every offset against the table's size, a parent comes before its child, so a damaged
   table gives wrong or missing lines and neither a crash nor a loop. Windows asks
   DbgHelp, as its examples do today. One line of CMake asks for all of it,
   `vtr_throw_trace(TARGET)`: the capture, `-g`, and the names and lines after the link.
   `vtr_trace_names` alone writes names, and `vtr_app` keeps to that, so hello-web does
   not change. (Since 2026-12-25, phase 12q, `vtr_app` writes the lines of the
   application's own calls, 658 bytes in hello-web, for its error page.) Linking the
   capture cannot do it by itself. It is an `INTERFACE` library,
   and CMake gives a step after the link (`add_custom_command(... POST_BUILD)`) to a
   target, never to a library's users. A deferred call can reach a program only while its
   directory is still being configured, which a library cannot know. A linker of our own
   put in the link's way would have to work with each linker and each of its options.
8. **The table of traces grows** in a hosted program: the first 16 (Windows 32) static as
   now, then further blocks from the system (16 KiB, Windows 64 KiB), never given back, on
   Linux found without a lock. A refusal is counted as today. That is 0124's "resources
   grow", instead of a number for the user to choose.
9. **A static C++ runtime on Linux** (`-static-libstdc++`, `-static`) **is not built.**
   Nothing in the tree links that way, so the work went to the other items; it is open in
   phase 12m. The design is a target `vtr::throw-trace-capture-static`, which wraps the
   throw at link time as an image does and, linked with a shared runtime by mistake, says
   so when the program starts.
10. **`print` compares an address with the program's start and end** before it asks a
    table, so an address in a shared library never gets a function of the program's.
    `name_table` keeps its offsets: a second call for addresses would have no caller but
    `print`.
11. **`vtr_trace_names` looks for its LLVM tools at configure time** and names the
    package, `llvm-20`. `-s` in the target's or the project's link options is refused
    there too.

### unwind

12. **`vtr::platform::print_trace()`** prints the calls that lead to it, in an image, from
    ordinary code or an interrupt handler, in the form of a panic's trace, on all five
    no-OS boards. It replaces the 30 lines that `unwind`'s guide had for it, and the walk
    is one file for all of them, `platforms/uefi-common/src/trace.cpp`.
13. **Through an interrupt.** The three HALs' entry stubs get an unwind table that marks
    an interrupted frame; `cursor` already looks such a frame up at its own address. The
    tables stand in an object of their own (`interrupted_frames.cpp`), which
    `print_trace()` links, so an image without it has none. They say where the interrupted
    stack pointer and address are, and on 64-bit Arm and RISC-V the return register; the
    registers that a function keeps for its caller the stubs do not change. On RISC-V the
    stack switch keeps the interrupted address in a word of its frame that was free: two
    instructions for an interrupt with a hook, none for others. On 64-bit Arm a fault
    inside a handler ends the trace at the function that failed, and it says so: the entry
    does not keep that stack pointer.
14. **The first and last instructions.** On x86-64 and RISC-V the tables the images have
    are exact in compiled code, but for four instructions of the x86-64 start-up. On
    64-bit Arm they are not: Clang describes the stack only after the prologue.
    `-fasynchronous-unwind-tables` makes them exact and costs 48,372 bytes in hello_web.
    Without it the interrupted function is always named, and a caller can be missing or
    wrong when the interrupt hits a prologue or an epilogue: 37 of 6,219 instructions in
    the probe. The output therefore says after an interrupted function that the next lines
    can be wrong, wherever the tables are not exact (both kinds of Arm): a wrong line that
    looks right is worse than none. There is no build option for the exact tables. Nobody
    asks for them, and an image that wants them adds the compiler's own flag.
15. **A crash's report names the function that failed and its callers** on the 64-bit
    boards, where it ended at the entry stub before. `vtr_uefi_image` and
    `vtr_kernel_image` link item 13's object and the panic that walks through it;
    `SHORT_CRASH_TRACE` leaves both out. `vtr_app` says so for hello-web's image, which
    stays byte for byte as it was until the Linux lead agrees (Open questions). The 32-bit
    boards' panic prints no trace, as before.

### cxxabi

16. **`<stdexcept>` in an image**, in the tree, because libstdc++'s refuses to compile
    there: `logic_error`, `runtime_error` and their seven children, with a constructor
    from `const char*`. There is none from `std::string`, which an image does not have. A
    text in the image's read-only data is kept by address and takes no memory. Any other
    is copied, with a count that copies share, into memory that comes the way item 18's
    does, so the general heap is not linked for it either.
17. **When no memory is left for the text**, the exception is thrown all the same, with
    its own type, and `what()` is "(no memory was left for this error's text)". A hosted
    runtime throws `std::bad_alloc` instead. Here the type decides which handler runs, and
    the first failure is the one to report. The answer comes at once (0124).
18. **An exception that does not fit a slot, or finds none free, comes from memory.** An
    image then has no limit on the size or the number of its exceptions but its memory, as
    0124 wants.
    - *Which memory.* The runtime calls two functions that a platform defines,
      `vtr_exception_take` and `vtr_exception_give`; with none defined there are the slots
      alone. The platforms take it from the page heap's `default_pool`, which every image
      has for its coroutine frames. The general heap is not linked for this.
    - *What stays for when memory is out.* A core has four slots, as before. One is the
      fast way: a program that throws, catches and goes on never asks for memory. The next
      exceptions ask for memory first, and take one of the other three slots only when
      there is none. So exceptions that are kept use up memory, not slots, and with
      forty of them held and no memory left, `bad_alloc` and small exceptions still have
      three. Each is 64 bytes; the largest that hello_web throws has 24.
    - *What the fast way costs:* 143 instructions to allocate, throw, catch and end
      one exception, without the unwinding; before this item it was 147, and 175 in its
      first version. The 28 more were not for memory, which it does not ask for: 22 went
      into taking the slot, as all four were counted first, 9 into the comparison with
      the last one caught, 5 into the end of the handler, less 8 in giving the slot back.
      Now only the first slot is looked at, the room for the object is not cleared (the
      throw fills it), and the comparison is one of two addresses.
    - *When both are gone* the program ends, with one of two lines: "no memory for an
      exception, and every slot is taken" and "no memory for an exception too large for a
      slot".
    - *Which core.* An exception stays on the core that threw it (0096); that core gives
      the memory back, and a release on another panics as before.
    - *Where the heap may not be entered.* An interrupt handler does not throw. The heap
      answers a refusal first and its caller throws `bad_alloc`, so no throw starts inside
      it.
    - *Dependents and foreign exceptions.* `std::rethrow_exception` needs a record of its
      own, and so does another runtime's exception while it is caught. Both come the same
      way. `std::current_exception` counts a reference and takes nothing.
    - *Handlers inside each other* and, on Cortex-M, cleanups inside each other are lists
      through the records now, so they have no depth limit either.
    - *The trace* lies in the same piece, after the exception, so it comes and goes with
      it. A piece that has room only for the exception is taken without a trace, counted.
19. **Dropped: two settings for the slots, and a check of each throw's size at link
    time.** Both existed only to cope with the pool's limit, which item 18 takes away.
20. **An exception that nobody catches in an image is named without asking:**
    `uncaught TYPE: TEXT`, then the panic. The type is `std::type_info`'s `name()`, as in
    the panic of a detached task; a control character of the text is a `?`, so it stays
    one line. The platforms' weak `std::terminate` calls cxxabi's `vtr_print_exception`
    when the image has it. It lies in one object with `__cxa_throw`, so an image that
    never throws has only the question (`clock_contract_no_throw_footprint`).
    `print_uncaught()` replaces both by the whole report. To spell the type as C++ does
    would cost hello_minimal another 187 bytes on x86-64 and 268 on 64-bit Arm, for a line
    that few images ever print: left out.

## Who uses it

| New | User |
|---|---|
| `print`, `print(e, line)` | the examples of three components, each of which prints by itself today |
| `print_uncaught`, a detached task's trace | `throw_trace_uncaught.cpp`; any program with `start_detached` |
| lines for inlined functions | `print`; the examples need `noinline` today |
| `find(exception_ptr)` | `print`, for `catch (...)` |
| `print_trace`, the stubs' tables | `guides_panic_demo.cpp`, `interrupt_hook.cpp`; every image's crash report but hello-web's |
| the table that grows | outside: 32 threads that throw at once lose one trace in six today |
| `<stdexcept>` | `cxxabi_image.cpp`, which `guides_qemu` boots; outside: an image's application code |
| exceptions from memory | every image; `coro_exceptions` keeps twenty failures of its tasks |
| an uncaught exception's line | every image that throws |

## What it costs

| | Who does not use it | Who does |
|---|---|---|
| `print` with lines | 0 | capture, readers and printing together: 15.4 KB of code on x86-64, 19.6 KB on 64-bit Arm, 5.2 KB on RISC-V, 5.5 KB on Cortex-M |
| line table | 0 | 1.2 to 4.3 KB for the examples; 178 KB for hello_web (its name table: 76 KB) |
| a throw | 0 | as today: 1.2 to 2.0 µs more on Linux, 0.8 on Windows; `print` adds nothing to it |
| detached task | 0 on Linux and in images; Windows: 8 bytes and a test | the printer |
| interrupted frames | 0 | a table of 56 bytes on x86-64, 72 on 64-bit Arm, 116 on RISC-V |
| a crash's callers | 0 with `SHORT_CRASH_TRACE` | hello_web on x86-64: 144 bytes of code and 64 of data; on 64-bit Arm 160 of data, the code in padding |
| exact tables on Arm | 0 (off) | 48,372 bytes in hello_web, 10,424 in hello_minimal; x86-64 and RISC-V: 0 |
| exceptions from memory | every image has it: hello_minimal's symbols grow by 754 bytes on x86-64 and 692 on 64-bit Arm | hello_web, with the capture: 1,952 and 1,692 bytes |
| an uncaught exception's line | an image that never throws: 46 bytes on x86-64, 52 on 64-bit Arm (is the printer there?) | hello_minimal's symbols: 282 bytes on x86-64, 333 on 64-bit Arm |
| `<stdexcept>` | 0 | 2.4 KB of an x86-64 image for all nine classes; 24 bytes an object |

The times of a throw are those in the READMEs of today, on a Ryzen 9 5950X.

## Alternatives

- **DWARF read in the process.** File and line without a build step, also for shared
  libraries. It means `.debug_line`, `.debug_info` with its abbreviations and ranges for
  the inlined functions, and split and compressed forms: a parser of a file that may be
  damaged, run while the program is failing. The table needs none of it, and works in an
  image. Left out, not half built.
- **A tool afterwards only.** `symbolize.py` stays for programs without a table; as the
  only way it asks a user for a second step for each failure.
- **Lines in every image by default**: hello_web would grow by 178 KB.
- **`print` as a string or a `std::formatter`**: needs memory when memory is out.
- **A guide's lines instead of `print_uncaught`**: it is seven lines on Linux, but wrong
  on Windows (threads) and impossible for a detached task.
- **The weak function in coro's library, not its header**: measured first. The linker
  takes the first definition it meets, so with throw-trace before coro on the command line
  a program got the printer without asking.
- **The stubs' tables in the stubs' own file**: every image pays them.
- **Reading a function's instructions** to find the return address in a prologue on Arm:
  no table, but a decoder that must know what each compiler emits.
- **`std::bad_alloc` when a text finds no memory**: see 17.
- **All four slots before any memory** (18): simpler, but four kept failures would leave
  nothing for a throw when memory is out.
- **The general heap for exceptions**: an image without one would get 0205's heap for
  this alone.

## Left out

- `/MD` on Windows. The runtime is then another module's code, which the linker cannot
  wrap. The build's message names the reason. A vectored exception handler could see those
  throws: an open item, not tried.
- The line at which a waiting task waits (0107 item 5).
- Lines of functions in shared libraries: their file and offset are printed.
- A program that unloads a library while it keeps an exception from it: the guide says
  that the library has to stay.

## Open questions

For the leads, not the owner:

- Whether the web applications' images, hello-web's among them, take the longer crash
  report too (item 15; its cost is in the table above). They are the Linux lead's; Claude
  would say yes. It is the one word `SHORT_CRASH_TRACE` in `vtr_app_uefi`
  (`cmake/vtr-app.cmake`), which builds them all.

## Evidence

### What was tried

Probes of 2026-12-25; none is in the tree.

- **Interrupts, x86-64** (QEMU with KVM): a debug exception after every instruction of a
  program with calls, `alloca`, pushed arguments, `std::sort` and `memcpy`, and in each a
  walk compared with a list of return addresses kept beside it. 10,356 instructions, 825
  of them the first of a function or after a return, none wrong; the same with the tables
  in an object of their own.
- **64-bit Arm** (QEMU): the same by software step. 6,219 instructions; 37 wrong with
  today's tables, none with asynchronous ones.
- **RV32** (QEMU, one instruction at a time): 5,743 timer interrupts at 112 places, 120 at
  a return, 70 at a `cm.push`; none wrong. Not every instruction: the machine has no step.
- **The tables read, not run**: each instruction of hello_web that moves the stack pointer
  compared with the table. x86-64: 4 of 21,755 differ, all in start-up (`efi_main` and
  `setup_cpu`). Arm: 2,003 of 2,023 stack moves differ, and 1 of 4,446 with asynchronous
  tables.
- **`exception_ptr` to `std::exception` without a throw**: ten kinds of exception, GCC 14
  and Clang 20, `-O0` and `-O2`, each as a real `catch` decides. libstdc++ only: the
  image's `type_info.hpp` has the same `__do_catch`, not yet called this way.
- **A static runtime**: throws traced in all 12 combinations of two compilers, two linkers
  and the static forms, the library's own throws and threads included.
- **Sizes from the code**: every throw read in hello_web (x86-64: 20, Arm: 14), in
  `web_error_test` for five presets (17 each) and in RISC-V's `unwind_frames` (41).
  Cortex-M was not tried.
- **The weak function**: GCC and Clang on Linux with both linkers, right in either order
  from the header; Windows refuses it. In hello_web (x86-64) no function changed its size;
  `.text` grew by 16 bytes of padding and `.data` shrank by 16. In
  `throw_trace_awaited` (Linux, Clang) no section changed.
- **Windows threads**: a handler set in `main` was not called for a throw in another
  thread, nor a process-wide exception filter; from a callback at thread start it was.
- **A fresh reader** had the header alone and was asked to break it: 15 findings. Items 2
  (a callable without `noexcept`), 3, 4 (heading, a later handler, Windows threads), 19
  and the rows for a copy, a null pointer and hostile text come from it.

### What shows it now

Each has mutation entries in the `tests/mutations.json` of its component.

- Items 1 to 6, 8 and 10: `throw_trace_print_test`, `throw_trace_linux_test`,
  `throw_trace_windows_test`, and in the five no-OS images `throw_print_detached_qemu` and
  `throw_print_terminate_qemu`.
- Items 7 and 11: `tools/tests/test_trace_names.py` and the fuzz target
  `throw_trace_lines_fuzz`.
- Items 12 and 13: `interrupt_hook_qemu` on the five boards. It holds known values in the
  kept registers when the interrupt comes and finds them again by the walk.
- Item 15: `guides_panic_qemu` and `kernel_guides_virt_qemu`, whose addresses
  `symbolize.py` names in the test.
- Items 16 and 17: `std_errors_qemu`. Item 18: `throw_lifetime_qemu` and
  `cxxabi_runtime_test`.
- Item 20: `unwind_frames_uncaught_qemu` and `unwind_frames_uncaught_what_qemu`.
- Not shown: a crash on hello-web's image with the longer report, which waits for the
  open question.
