# hyperv-board

Status: experimental (0.1.0). Decision 0269.

Names: target `vtr::hyperv-board`, include `<vtr/hyperv_board/...>`, namespace
`vtr::hyperv`.

A virtual machine on Hyper-V as a `net::board`, so that `net::machine net(board);` is its
network and a program for `net::network` runs on it unchanged. It joins `hyperv`, which
has the machine and its adapter, to `net-config`, which has the addresses and names, and
adds no protocol of its own. x86-64 only. How to use it: [USAGE.md](USAGE.md).

- The machine is on the host's bus for as long as the board lives, with its adapter
  started.
- The adapter may be taken away and another added while the program runs. The person at
  the machine is told why there is no network and what cures it.
- "Shut Down" in Hyper-V Manager is a token, `off()`, as each board has one for the
  program of a device.
- With `platform::multicore<hv::board>`, a program on all of the machine's processors, at
  one address (`net::run_on_every_core`). Each has a channel of the adapter for its own
  connections, as far as the host gives them, and the board prints which has which.
- A simulated board, on a simulated host in a simulated office, for tests.

API: `vtr/hyperv_board/board.hpp` (`board`), `vtr/hyperv_board/network_adapter.hpp`
(`network_adapter`, its card), `vtr/hyperv_board/testing/board.hpp` (`testing::board`,
`testing::board_options`).

```cpp
hv::board board(&print_line);
net::machine net(board, {.hostname = "clip"});
net::run(net, [&](auto& on) { return share_clipboard(on, board.vm()); });
```

Example: `examples/clipboard_day.cpp` (a clipboard for a network, whose machine loses its
adapter for ten seconds).

Standards: none of its own; `hyperv` and `net-config` name theirs.

Untrusted input: none of its own; what the host and the network send is parsed by
`hyperv`, `netstack` and `net-config`, which fuzz it.
Footprint gate: `hyperv_footprint`, which this shares.

## Files
- `include/vtr/hyperv_board/board.hpp`: the boards of an image: `board`, and `lanes_board`
  with a channel for each processor.
- `include/vtr/hyperv_board/network_adapter.hpp`: the card that `board` makes, a handle
  that can be moved.
- `include/vtr/hyperv_board/lanes_adapter.hpp`: the one that `lanes_board` makes.
- `include/vtr/hyperv_board/other_core.hpp`: what each further processor has: a loop that
  sleeps on that processor's own timer of the host.
- `include/vtr/hyperv_board/lanes_core.hpp`: the same with its own channel.
- `include/vtr/hyperv_board/detail/time_on_bus.hpp`: joining and leaving the bus, for all
  boards.
- `include/vtr/hyperv_board/detail/lanes_on_bus.hpp`: when the adapter works for the
  processors of a program, when it comes back, and the lines about its channels.
- `include/vtr/hyperv_board/testing/lanes_core.hpp`: a further processor of the simulated
  machine.
- `include/vtr/hyperv_board/detail/power_button.hpp`: what `off()` listens with.
- `include/vtr/hyperv_board/detail/adapter_news.hpp`: the lines about the adapter.
- `include/vtr/hyperv_board/testing/board.hpp`: both boards on the simulated host.
- `examples/clipboard.hpp`, `examples/clipboard_page.hpp`: the guide's program and its
  page; `examples/clipboard_image.cpp` runs it in an image, `examples/clipboard_day.cpp`
  on the simulated board, with two neighbors of the office.
- `tests/browser/clipboard_test.html`: the page in a browser.

## Ownership, cancellation, allocation

The board outlives its `net::machine`, and that outlives its programs. One network at a
time, and one board for an image, as the processor's interrupts are its.

The board's constructor runs the loop until the machine is on the bus, and its destructor
until the devices have stopped and the bus is left, within `guest::run`'s bounds. Between
the two, one detached coroutine holds the machine on the bus: `guest::on_bus` with a
program that sleeps until the destructor.

When a network ends, the frames that it was still sending lie in its buffers, whose memory
goes with it. The card therefore waits a second for the host to give them back. When some
are still out, the machine leaves the bus, since the host then forgets them; it waits up
to 100 s for that, also for a host that was silent before. When they are not back even
then, the program panics: memory that a host may still read is about to be somebody
else's.

The next `net::machine` joins the bus again after such a leave. When the host had left
something of the last network's unanswered, an opening or the return of memory, it leaves
first: nothing but the leave ends that. An answer that may still come is given a second.

The bus and the drivers run on the machine's own loop, and the network and the program on
the board's, `loop()`, which turns the other with each of its polls. The end of a network
and that of the board turn the machine's alone, so nothing that sleeps on `loop()` goes on
when its network is gone. A coroutine that the program started by itself and left is
waited for and told of, as on every machine; one that waits for the host goes on when that
answers, also at these ends. The host interrupts a processor for the network's frames only
while it sleeps: each loop asks its channels before each sleep, as `hyperv` says. A
program that also waits for `shutdown_requested` therefore ends that wait itself, with
`exec::when_any` or the token of `exec::with_scope`: `spawn`ed, `net::run` waits for a
wish that may never come.

`off()` does that by itself. Its first call begins to listen for the host's wish, on the
machine's loop, until the machine leaves the bus; and it listens again each time the
machine is back there, for the same token, which lives as long as the board. When the
token is requested, the host has our yes, and waits for this machine to go: the program
ends, and starts the machine again when `wants_restart()`. A program that does not call it
does not listen and links none of it: in the image `clipboard_uefi` it costs a pointer in
the board and 17 bytes of code where the board ends.

A device of the program's own, such as a `disk_controller`, is made with `board.vm()` and
destroyed before the board. `hyperv`'s README says what a device owes to its machine.

What allocates: the coroutines of `join` and `on_bus` from the heap when the machine
joins, and the adapter's pages, as `hyperv` says; `off()` the listener, its coroutines and
the pages of `shutdown_requested`. Sending and receiving allocates nothing.

### Errors

- The board's constructor throws what `machine()` throws (`unsupported_feature` on another
  hypervisor) and what `guest::run` throws before its program (`out_of_space`,
  `io_failure`). The machine has left the bus then.
- `make_card`, which `net::machine`'s constructor calls, throws the latter when the
  machine has to join again. Otherwise it does not throw.
- `off()` throws `out_of_space` without memory for the listener, and may be called again.
  Without pages to share with the host it does not throw, and tries again every ten
  seconds.
- A second `net::machine` while the first lives panics, and so does the end of a board
  that a coroutine still waits on, as a detached one for `shutdown_requested`.
- The destructor throws nothing. What went wrong at the end is `vm().trouble()`, and it is
  printed.
- Without an adapter nothing fails: `link_up()` is false, `net::machine` says so, and the
  board says why.
- `detail::time_on_bus` is a conversion boundary: it catches what `on_bus` throws and
  throws it again from `join`.

## Limits and frames

The objects on x86-64 with Clang 20: `board` 3,392 bytes, `network_adapter` 32, and a
`net::machine` on it 7,704. The coroutines that stay while the machine is on the bus have
72 and 152 bytes in the image `clipboard_uefi`, besides `hyperv`'s own.

## Known hazards

- **A `static` board never leaves the bus**, since an image runs no destructors of
  `static`s. A host that goes on after that image, as at a restart without a reset, may
  still write to its memory. Make the board a local of a function.
- **A host that falls silent is no failure of the program's.** The network goes, and the
  program waits for it. The machine joins the bus anew only when the next `net::machine`
  is made on the board.
- **Between two networks the machine may be off the bus**, after a network that ended
  while the host did not answer. `vm().running()` says so; `vm().first(...)` finds nothing
  until the next `net::machine` is made. Nor does `off()` hear anything until then.
- **`off()` and `shutdown_requested` at once.** The host has one channel for its wish, so
  one of the two hears of it a pause later, a minute at most. Use one of them.

## Not supported

- More than one network adapter: the first that the host offers.
- More channels than processors. A processor for which the host gives no channel sends
  through the first one, and gets its frames from the others. The bus and all other
  devices are the first processor's.
- Hyper-V on Arm.

## Verification

`hyperv_board_test` (13 cases): `net::network`'s contract on `net::machine` with this
board; the processor's instructions for AES-GCM; an adapter that is taken away and
replaced, with another hardware address and with the same; none at first; a shutdown; two
networks one after the other with a disk controller beside them; a host that is silent
from the start, and one that later keeps the adapter's memory; frames that the host keeps,
until the leave and beyond it; and a program inside a program. `hyperv_board_silence_test`
(9 cases): what one network leaves to the next when the host does not answer, coroutines
that nobody waits for, two machines before one DHCPv6 server, a second network beside the
first, and a wait that outlives the board. `hyperv_board_random_test` (2 cases): 200
random machines from fixed seeds, and 200 whose programs also read a disk and the clock,
wait for a shutdown and ask for `off()`; 50 of each in a build without optimization.
`hyperv_board_off_test` (10 cases): `off()` in one time on the bus, across two and between
them, without memory, and in a program that ends by itself; what the board says of its
adapter. `hyperv_board_memory_test` (5 cases): each block of memory that a join, `off()` or
a program on three processors asks for, refused in its turn, and none at the end.
`clipboard_day_runs`: the clipboard by its name, across a change of the adapter.

`hyperv_board_lanes_test` (17 cases), a channel for each processor: 2, 3, 4 and 8 of them,
the short writes of one turn, which leave as it ends in one frame that the host is told
of, a channel that is full, which a socket says beforehand, connections in both
directions, a group's datagrams, fewer channels than processors, another adapter with
fewer or more, one that goes while processors join or end, one program after another, a
host that is silent or keeps memory at the end, a processor that computes, a program that
throws, and what the board prints. `hyperv_board_threads_test` (3 cases): such programs
with a thread for each processor, which ThreadSanitizer judges. `hyperv_board_sleep_test`
(3 cases): the first processor and a further one are interrupted for their frames while
they sleep and not while they are awake; and an end after the host finished in silence,
while a processor computed.

`hyperv_board_cores_test` (3 cases), four processors on the simulated host with its one
channel: the network's contract on each, guests at each before and after another adapter,
and "Shut Down". What one of them sleeps on is tested in QEMU, `every_core_hyperv_qemu`
and `every_core_hyperv_old_apic_qemu` of `examples/every-core`. Its `ferry_hyperv_uefi`
has served on every core of a real Hyper-V with 4 and with 8 processors, 2026-12-29.

`hyperv_board_clipboard_test` (3 cases) and `hyperv_board_clipboard_page_test`: what
strangers can put on the clipboard, at the server and in a browser. In QEMU,
`clipboard_qemu` and `clipboard_elsewhere_qemu` of `examples/clipboard`, and
`plant_pot_hyperv_qemu` of `examples/plant-pot`, which uses `off()`. Mutations:
`tests/mutations.json`.

`clipboard_uefi` has run on a real Hyper-V, 2026-12-27, Windows build 26300: the page and
a text by the address, and the adapter taken away and replaced, after which the machine
had another address, its name again and still the text. `plant_pot_hyperv_uefi` has, too:
with an adapter it had its address, and Windows asked it and watered it, and without one
it printed the line that says where to add one. Not tried there: "Shut Down" (and so
`off()`), `clip.local` looked up from Windows, two clients at once.

## Benchmarks

A turn of the machine with its adapter started and no news, on the simulated host, the
simulated office's turn included: 67 ns. An image has a turn after each interrupt and
before each sleep, without an office but with a read of the host's real clock. The turn is
that of two loops: the program's, and the machine's own, on which the drivers run and
which goes on when the program's has ended. AMD Ryzen 9 5950X, not pinned, Clang 20.1.2
(linux-clang), 2026-12-27, the fastest of 5 runs on a quiet machine. Again with
`tools/bench/collect.py --preset linux-clang --runs 5 hyperv_board_bench`. What a frame
costs is in `hyperv`'s README: the board's card hands it on.
