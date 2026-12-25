# 0256: Memory and the core, from their examples

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-25)
- Date: 2026-12-25
- Phase: 12m (batch 1)
- Governs: `libraries/core/core/`, `libraries/core/random/`, `libraries/core/telemetry/`,
  `libraries/core/allocators/`, `libraries/core/gheap/`, `libraries/core/buffer/`,
  `hal/linux/gheap-linux/`, `hal/linux/allocators-hosted/`,
  `hal/windows/allocators-windows/`, `hal/windows/gheap-windows/`

## Context

The guides of these six libraries (12l) each end with a list of lines that a program
should not have to write. Phase 12m asks for the API under which the wanted program can be
written (the owner, 2026-12-23: "improving the APIs itself from the perspetive of a
shippable highly concise and understandable example"). This record says which calls
change, what they cost a program that does not use them, and who has to change.

Bounds: `hello_web` does not grow from what it does not call; today's calls go on
compiling unless a count of their users is given here; 0096 (what throws), 0119 and 0124
(leases, exhaustion is answered at once), 0205 (the heap) and 0251 (arenas, pools,
`append`) stand.

The calls are Claude's. The owner has not asked for them one by one.

### The target programs

One program a library, written first, as the specification: they ran on GCC 14 and Clang
20 with the same output, against a draft of the headers ("What was tried"). They are not
in the tree. Each guide still opens with one short program that makes one point, and the
targets' other scenes became the examples of the later sections.

## Decision

### core

- **1. Codes, names and texts once.** One function beside the enumeration replaces two
  functions, an object and a lambda.

  ```cpp
  // before
  inline constexpr vtr::error_domain domain{"png", [](std::uint16_t code) noexcept {
    return code == static_cast<std::uint16_t>(error::not_png) ? "not a PNG file"
                                                              : "the file is cut short"; }};
  constexpr const vtr::error_domain& domain_of(error) noexcept { return domain; }
  constexpr vtr::errc to_errc(error) noexcept { return vtr::errc::malformed; }
  // after
  constexpr vtr::error_list<error, 2> errors_of(error) noexcept {
    return {"png", {{error::not_png, "not a PNG file"}, {error::cut_short, "the file is cut short"}}};
  }
  ```

  The `errc` is the kind's usual one (item 2). A library whose codes differ in it writes
  `to_errc` beside the list, which then wins. A list of another length than it says does
  not compile, nor does an enumeration of more than 16 bits. But nothing finds a value
  that has no line in the list: it reads "unknown error". So `domain_of` and `to_errc`
  stay: 28 components have them, and a `describe` with a `switch` is checked by the
  compiler for a missing value. The list is for a small library or a program.
- **2. `raise<Kind>()`** without a code. Six kinds have a usual `errc` (`malformed_data`:
  `malformed`). `state_conflict` and `connection_failure` have none that would be right,
  so there the bare call does not compile. It is a default argument, not an overload: a
  second overload made `&vtr::raise<vtr::io_failure>` ambiguous, which `throw-trace`'s
  test takes.
- **3. Checked places:** `load_be32(file, 16)` and `store_be32(buffer, 16, v)`, and the
  same for 16, 32 and 64 bits in both orders. A place past the end panics: the length was
  the caller's to check, and a wrong check was a read of other memory before. The panic is
  for that mistake of the caller's, and not for a file that a stranger cut short: every
  example that reads one checks the length first, and the guide says so beside the call.
  The pointer forms stay for a parser that has checked its whole header.
- **4. `load_be64` and `store_be64`.** `crypto`, `hyperv`, `netstack` and `devicetree`
  each have their own today. They keep them in this batch: other sessions work there.
- **5. A copied hook is in no list,** and assigning an element leaves its own links alone.
  This is a defect today: a copy says `linked()`, and erasing it cuts the list.
- **6. `vtr::auto_unlink_hook`** leaves its list when it is destroyed. It derives from
  `list_hook`, so `intrusive_list<session>` takes either, and `list_hook` has no
  destructor as before. A queue has no such hook: to leave one takes the queue and a walk.
- **7. `for (session& s : list)`,** and over a `const` list. The rule is `for_each`'s: the
  loop may take the current element out, and no other. For that an iterator reads the next
  element before the current one is handed out. A body that takes that next one out panics
  at the following step. `for_each` stays.
- **8. `intrusive_queue` is not copied, and asserts that it is empty when it ends.** Not
  on the list: a copy compiles today and gives two queues over the same elements, after
  which the first is not empty and its elements say that they are in no queue. It can be
  moved (`take()`). The three users are the executor, which asserts the same already, and
  the immediate I2C and SPI buses.

### random

- **9. `const auto secret = random::make_key(chance);`** throws `io_failure` when the
  source has nothing. It takes a temporary too: `make_key(random::system_source{})`. The
  form that returns `bool` stays for a `noexcept` caller and for the 13 calls outside
  `random`; decision 0096 item 12 wants one form, which 13j's E9 settles.
- **10. A generator is not copied:** `generator bob = ada;` does not compile, `ada.copy()`
  does. It is still moved. One that was moved from would repeat what the new one gives;
  that is documented, and clang-tidy's use-after-move finds it.
- **11. `dice.between(1, 6)` is an `int`.** Two ends of one type give that type, unsigned
  64-bit ones too; two types give the `std::int64_t` of today, and a fraction does not
  compile. `cards[luck.below(cards.size())]` takes a size of 64 bits.
- **12. `std::ranges::shuffle(cards, luck)`** and the standard's distributions take a
  generator: it has `operator()`, `min` and `max`. `next()` stays. The order that a seed
  gives is the standard library's affair, so it differs between Linux and Windows; the
  guide says so, and a test that needs one order everywhere uses `below`.
- **13. The streams stay as they are.** `generator(secret)` and the program's own
  `siphash24_words(secret, {n})` still coincide when one key serves both. `derive` cannot
  coincide with a generator: it hashes two words and a generator one, and the length is
  part of the hash. The rule remains "one key, one use", and the guide shows `derive`.

### telemetry

- **14. Numbers where they are named:**

  ```cpp
  // before
  const telemetry::metric numbers[] = {{"sold", sold}, {"refused", refused},
                                       telemetry::gauge("free_seats", free_seats)};
  emit("tickets", numbers);
  // after
  emit("tickets", counter("sold", sold), counter("refused", refused),
       gauge("free_seats", free_seats));
  ```

  `report` hands each source an emitter that takes both forms, whatever the program's own
  emitter is. A source is a callable, or an object with a member `report(emit)`; anything
  else is refused with a sentence. `counter` stays the type it is; a call of it is now a
  checked constructor.
- **15. No number changes in silence.** A counter and a peak take an unsigned number, or a
  constant that is not negative (`{"sold", 7}`). An `int` variable or a fraction does not
  compile.
- **16. A signed gauge keeps its sign:** `gauge("freezer_celsius", -18)` prints
  `-18 gauge`. Text format 3 is format 2 and that line. In a `metric` it is the kind
  `gauge_below_zero`, whose value is the distance from zero, so that the value stays
  unsigned. `accumulate` adds gauges across zero. A fraction does not compile: name the
  unit smaller (`millicelsius`).
- **17. `telemetry::text(page)`** appends the lines to a `std::string`, or to anything
  with `append(std::string_view)`. When the string is refused memory, its
  `std::bad_alloc` reaches who asked for the page: the emitter is not `noexcept`, and
  nothing between them is. A test refuses it. The lines before it are in the page.
- **18. `accumulate` is `[[nodiscard]]`.** No caller in the tree drops the answer.
- **19. `telemetry::histogram<3> waited{30, 60, 300};`** in a header of its own.
  `add(45)`, and `report(emit, "popcorn.waited_seconds")` writes counters: `up_to_30`,
  `up_to_60`, `up_to_300`, `count` and `sum`. Each `up_to` includes the smaller ones, as
  the word says and as Prometheus counts. The steps are fixed when it is made, and a sum
  past 64 bits stays at the largest. `accumulate(all, one_threads)` adds two of the same
  steps, and answers false for others. 64 bytes for three steps; no allocation and no
  atomic.

### allocators

- **20. A refusal throws `std::bad_alloc`,** from `std_allocator` for every heap and from
  `memory_resource_adapter`, by way of one cold function. So does a size past the largest
  request.

  What an image does with it: the standard containers are not there (`<vector>`, `<list>`,
  `<map>` and `<string>` do not compile without an operating system in GCC 14's library),
  so only a container of the program's own can meet it. `std::bad_alloc` is in `cxxabi`,
  and nobody catching it ends in `std::terminate`, a panic as today, with another message.

  What it costs an image that throws nowhere of its own: 148 bytes of text and 16 of data
  over the panic (x86-64's `tick_demo` with one `std_allocator`, 98,924 to 99,072; the
  `.efi` file has the same size). The unwinder is not among them: every image on the
  platform's runtime has it already, `tick_demo` without the adapter too.

  Which `noexcept` functions of the tree it can now be thrown through: none.
  `std_allocator`, `memory_resource_adapter` and `free_list_heap` are named only in
  `allocators` itself, in the examples of `gheap` and `gheap-linux` and in
  `gheap_system_test` (`git grep`, 2026-12-25), and there no `noexcept` function holds a
  container on them. No image and no library uses either adapter.
- **21. `free_list_heap` is an allocator of the family:** it frees with a size, takes
  `natural` and any power of two as the alignment (above 16 it refused), and says
  `owns(p)`. A size near the largest wrapped around to a small one; it is refused.
- **22. `alloc::first_of<A, B>`:** from A while it has room, then from B; a block goes
  back to the one that owns it. A needs `owns`. `alloc::global<fast_heap>` is the
  allocator of a global object without a pointer in each container.

  It takes the second place in silence, which the arenas were cured of on 2026-12-24 by
  names that say it. Here the name says that there are two, and `fast_heap.owns(p)`
  answers which one served a block. `deallocate` asks the same each time: with
  `free_list_heap` two comparisons of an address, and no lookup.

  ```cpp
  using fast_first = alloc::first_of<alloc::global<fast_heap>, alloc::default_pool>;
  using sound = std::vector<float, alloc::std_allocator<float, fast_first>>;
  ```

- **23. `alloc::testing::counting<>`:** `out()`, `bytes_out()`, `taken()`, `refused()`,
  and `allow(n)` for a refusal after n more. `coro`'s and `simulation`'s own stay in this
  batch.
- **23a. `alloc::limited<Memory>`,** added while building: memory from another allocator,
  at most so many bytes at a time. The first draft of the guide wrote one by hand, where a
  stranger's upload meets a limit, and a reader broke it: two threads that both saw room
  both had it. Every server needs one, and the right order (take from the limit first,
  give back after a refusal) is not obvious. It counts what is asked for, and not what the
  memory below rounds up to. The alternative, the class in the guide's example alone,
  would be copied by each program.

### gheap

- **24. `gheap::heap_over<Pages, Entropy, Policy>`** makes the heap in a line, from two
  types that can be default constructed. A plain `memory_provider` whose page size is a
  constant is wrapped in a `mapped_provider` of that size.

  ```cpp
  using heap = vtr::gheap::heap_over<my_pages, my_random_numbers>;
  ```

  It is for a board, or a program that has pages of its own. Where there is an operating
  system `general_heap` is the one to take: `heap_over` registers no fork handlers, spins
  for the lock without giving the processor away, uses no huge pages, and has no clock, so
  free memory does not wait for its next use. A `Policy` gives it the last three; the fork
  handlers are the program's to register. Over pages that stay mapped it keeps a segment
  until every block in it is freed: 322 of 344 MiB with nine of ten pictures gone.

- **25. `heap::footprint()`** is the memory that the heap has from the system now: `held`
  and `overhead` less `returned`. The guide wanted `stats().in_use`. That name would be
  read as the bytes in blocks, which `buffer_pool::in_use()` nearly means, and a program
  that frees a block would ask why the number stayed.
- **26. A ready heap on Windows:** `vtr::gheap::general_heap` from
  `<vtr/gheap/windows.hpp>`, in a new component `hal/windows/gheap-windows`, over a
  `virtual_provider` that is a `paging_provider`. Its `decommit` is
  `DiscardVirtualMemory`: the pages leave the process and can be written again at once, as
  the contract asks. The commit charge stays until the segment goes; `MEM_DECOMMIT` would
  return it, and the next write would end the program. Large pages need a right that few
  accounts have, so it offers 4 KiB pages and says so. Measured by its test on Windows 11:
  of 200 MiB in blocks of 4,000 bytes one block in 200 stays, and the process has 21 MiB
  in memory and is charged for 204. The README says that in its first lines.
- **27. The bound on kept memory is not changed here.** What to measure is under
  "Consequences".

A reader of the built heap found four things that were then added:

- **An array as pages: `gheap::pages_in<memory>`.** `span_provider` and `mapped_provider`
  do not join what comes back, so a heap over them can refuse a load that it served
  before. This one keeps a table with an entry for each run of 2 MiB, or what the program
  says, and joins neighbours.
- **A refusal gives up the cache first.** When the pages are gone the heap drops its
  cached segments, the oldest first, and asks again after each, before it answers no.
- **Large blocks give back too.** Only the small ones' path looked at the cache's age, so
  a program of large blocks alone kept what it freed.
- **The system's providers may be shared by threads:** `mmap_provider` and
  `virtual_provider` count what they mapped in an atomic, touched at a system call only.
  `gheap-windows`' README says besides that each program and each DLL has its own heap:
  what one allocates the other must not free.

### buffer

- **28. `page.prepend(header)`** copies text or bytes in front, with `append`'s rules: too
  long is a broken contract, a writable `char` array does not compile.
- **29. `vtr::lease::lend(s.pixels, s)`** calls `s.give_back()` when the lease ends. It
  has to be `noexcept`, which the call checks. Whoever needs the storage's address keeps
  the constructor.
- **30. `vtr::share(std::move(message))`** needs no plan: the 40 bytes go into the room in
  front, or else into the room behind. With neither it returns an empty slice, and the
  message is still the caller's. Before, it panicked, and a stranger's full packet could
  make it.

  The counter defaults to `local_count`, because a program here is on one core first
  ("single core first" in `CLAUDE.md`), and a slice does not go to another thread by
  itself. A program that sends slices to other threads writes
  `vtr::share<vtr::atomic_count>(std::move(message))` and gets a `shared_slice`, another
  type, so a queue between threads that takes those refuses a `local_slice`.
- **31. `chain::push_back(std::move(packet))` leaves a refused packet with the caller.**
  The parameter is a reference; a copyable slice can still be passed by name.
- **32. `vtr::line_reader`** is given one lease as its room, whose size is the longest
  line:

  ```cpp
  vtr::line_reader lines(longest_line.borrow()); // or a pool's lease
  auto rest = packet.bytes();
  while (const auto said = lines.next(rest))
    answer(*said);
  if (lines.too_long())
    hang_up();
  ```

  A line that lies whole in a packet is a view of it and is not copied; only one that is
  cut is put together in the room. So it is 48 bytes and its room, and never holds a
  packet: letters that come one by one cannot hold a buffer each, and an empty pool has
  nothing to refuse after the start. The limit counts the bytes before the line feed, a CR
  included. A room that is an empty lease refuses every line that has a byte. A line feed
  alone ends a line; `bare_line_feed()` says that it did, for a protocol in which another
  program might see the end elsewhere.
- **33. `io_vector` goes.** It has no caller and no plan item, and `io::gather` has the
  job.
- **34. `share` and `chain` stay.** Decision 0053 item 9 keeps slices for one body sent on
  many connections, and `chain` is the only way to read across leases without a copy.
  Neither has a user in the tree; the plan's item stays open for a first one. The
  candidate for `share` was hello-web's log page, and it is not one: its viewers do all
  get the same text, but the lines lie in one ring that every stream reads at its own
  position, and a stream copies the line that it is sending (`vtr/web/live_log.hpp`).
  Slices would save that one line for each viewer and need a block with a count for each
  line kept. Alternative: both go too, 290 lines.

With `lend`, a release function is a member of the program's own object, which may well
fill the lease again. So a lease or slice lets go of its storage before the function runs,
and what a lease held goes back after it has the new storage. `append('P')`, 80 bytes of
what was there, does not compile.

Readers of the built guide found three more ways to go wrong, and they are closed:

- **`static_storage` is neither copied nor moved.** A client with its room and its
  `line_reader`, kept in a vector, wrote a stranger's bytes into freed memory when the
  vector grew. No program in the tree copies or moves one.
- **Counts of bytes are `std::size_t`** in `append`, `prepend`, `commit`, `clear`, the
  trims and `sub`. A `std::size_t` was cut to its low 32 bits, and the caller got less
  room than it had asked for.
- **`share()` of an empty lease is an empty slice,** since that is what a pool gives when
  it has none left.

These lines are in every program that has a lease: `hello_web`'s code is 656 bytes smaller
on kvm-x86_64 and 2,048 on qemu-aarch64, from what the compiler then inlines or leaves
out.

## What it costs, and who changes

| | A program that does not use it | Calls that must change |
|---|---|---|
| core 1 to 4 | nothing | none |
| core 5 to 7 | nothing; the hooks' sizes are the same | none |
| core 8 | a compare where a queue is destroyed; the executor has it already | none |
| random 9, 10, 12 | nothing | 1: `random`'s own example, which copies to show the defect |
| random 11 | at a call with two `int`s, 5 bytes (Clang) or 11 (GCC) | 3 in `dhcp` and `dhcp6` are written with `std::int64_t`, to add no byte to `hello_web`; a mutation entry of `dhcp6` quotes one of the two lines |
| telemetry 14 to 19 | nothing in `hello_web`, which writes no such lines; the web app's `format_line` grows by 32 bytes for the sign | none |
| allocators 20 to 23 | nothing | none |
| gheap 24 to 26 | nothing; a heap's refusal and large blocks as above | none |
| buffer 28 to 32 | nothing but the order in which a lease gives back, above | none |
| buffer 33 | nothing | none outside `buffer`'s test |

No new field, allocation or global in any object that existed before, and no atomic but
the two providers' counts. "Nothing" was read from the code and from object files before
the build; what `footprint.py diff` measured on `hello_web` is under "As built".

## Alternatives

- **Item 1, a code as an object**
  (`inline constexpr failure_code<malformed_data> not_png{"not a PNG file"};`): shorter
  still. But a `failure` holds a domain and a number, not a text, so each code would be a
  domain of its own, and nobody could `switch` over a library's codes. A macro: turned
  down.
- **Item 3, throw or an `optional`:** a throw of `malformed_data` would save the check of
  the length, but `core` cannot know that the bytes are a stranger's; an `optional` moves
  the check to each call.
- **Item 5, a hook that cannot be copied:** tried on the tree; one test copies an element
  (`hal/bcm2835/tests/bcm2835_sdhost_test.cpp`). It would forbid copying the whole
  element, for one part of it that has a right meaning.
- **Item 7, a plain iterator:** 8 bytes instead of 16. Taking the current element out
  would then end the loop in freed links.
- **Item 9, only the throwing form:** 11 calls in others' components would change now.
- **Item 10, a move that gives the source a new stream:** two hashes for each move, in
  every image that passes a generator along.
- **Item 13, a constant in what they hash:** either a quarter more rounds a draw (10 for
  8), or two hashes for each generator made. All seeded sequences would change: 58 test,
  twin and example files make a generator or a seeded source by hand, 245 use the
  simulator, whose delays are such a sequence, and 144 examples that use either have
  checked output. How many of them would fail was not measured. No program in the tree
  uses one key twice.
- **Item 16, refuse signed numbers:** no byte more in the web app, and nobody could report
  a temperature.
- **Item 19, one counter for each range:** adds as well, but a reader has to sum to answer
  "how many waited a minute at most".
- **Item 20, the panic of today:** where a stranger chose a length, `resize` ends the
  server, and every other allocator of a standard container throws.
- **Item 26, in `allocators-windows`:** it would then need `gheap` and `random-windows`.
- **Item 30, an allocation for the count:** `buffer` allocates nothing, and a pool's
  buffer nearly always has the room.
- **Item 32, lines over a `chain` of leases:** tried twice by the guide's author and
  broken twice by a reader: a buffer held for each letter, and an answer that depended on
  the cuts. A callback for each line: the caller could not stop, or await, between two
  lines.
- **Item 33, keep it:** 30 lines that nobody uses and everybody reads.

## Consequences

- Order: core, random, telemetry, allocators, gheap with Windows, buffer. `random` throws
  by item 2, and `gheap`'s guide needs item 20.
- A mapped provider never gives pages back, so a heap over a board's own pages keeps most
  of a burst (item 24). `heap_over` cannot change that; it is open in phase 13i ("Memory
  return"). The photo cache stays on `general_heap`, which keeps 127 MiB there.
- **To be measured before the bound changes** (12m's question on `gheap`; it stays an
  item): the memory that `gheap_linux_frugal` keeps, with the bound in pages and in bytes;
  the time and the page faults of the load that swings
  (`hal/linux/gheap-linux/README.md`); the instructions of a local free, which would have
  to count bytes; and for returning 4 KiB pages inside a page in use, the free lists'
  rebuilding, a call and a page.
- Revisit item 13 if a program is found that needs one key for two uses.

## Evidence

### What was tried

2026-12-25, GCC 14 and Clang 20, against a draft of the headers that is not in the tree.

- **The target programs** compile with `-Wall -Wextra -Wconversion` and print the same
  with both compilers.
- **The tree against the draft:** `-fsyntax-only` with Clang of 1256 files of linux-clang
  (without benchmarks, fuzz targets and the libraries for numbers and media) and of 240 of
  kvm-x86_64. What failed for the draft: `random_no_chance.cpp`, which copies a generator;
  one test for each of two choices that were then changed (items 2 and 5); and tests of
  `ip` and `tls` where a new `vtr::detail` in `endian.hpp` met their own `detail`, so that
  namespace gets another name. The rest are files that a build generates. The Windows
  preset was not tried.
- **The defects,** shown on today's headers: a copy of the second of three elements,
  erased, leaves 2 in the list; a copied queue, emptied, leaves the first one not empty,
  and its first element in no queue.
- **`line_reader`:** every text of up to 7 letters of `a`, CR and LF, each cut in every
  way, with limits from 0 to 5: 1,007,772 runs agree with a plain reference, also under
  AddressSanitizer and UndefinedBehaviorSanitizer.
- **Sizes** (`-O2`, Clang and GCC): `between` with two `int`s 17 to 22 and 21 to 32 bytes,
  with `std::int64_t` unchanged; `format_line` with GCC 641 to 704, 361 to 403 at `-Os`;
  `share` 138 to 176 and 183 to 276; a checked load after the program's own check of the
  length 21 as with pointers, 29 for 25 with GCC.
- **An image's object file** with one `std_allocator` over the default pool (kvm-x86_64's
  flags): 11,285 bytes of text with the panic, 10,949 with the throw (the image: item 20).
- **`heap_over`:** 2,000 pictures of 290 MiB in 344 MiB; with 200 left, 127 MiB over
  `mmap_provider` and 322 over `pages_provider`, without `give_back()`.

### As built

2026-12-25, in the tree.

- **The guides' programs** are the components' examples, and ctest compares their output on
  GCC and Clang.
- **Tests:** each library's own on linux-gcc, linux-clang, windows-clang and linux-asan;
  those with threads on linux-tsan. `vtr_freestanding_probe` uses a heap in an array, a
  shared lease and a line reader on kvm-x86_64, qemu-aarch64, qemu-cortex-m and
  qemu-riscv32.
- **`footprint.py diff` on `hello_web`:** telemetry and allocators 0 bytes; buffer as above.
  The web app's UEFI image grows by 32 bytes for the sign of a gauge.
- **Mutations:** each component's `tests/mutations.json`.
- **Not measured on a quiet machine:** `gheap_windows_bench`. A first look, with the machine
  at a load of 3.5, has the heap at 5 ns for 64 bytes where Windows' own takes 29.
