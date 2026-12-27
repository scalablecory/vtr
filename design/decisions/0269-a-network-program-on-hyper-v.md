# 0269: A network program on Hyper-V in one object

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-27)
- Date: 2026-12-27
- Phase: 12m (the item of `hyperv`)
- Governs: `hal/hyperv/`, `hal/hyperv-board/`, `examples/clipboard/`,
  `libraries/net/net-config/`, `libraries/net/net-config-testing/`,
  `libraries/net/network/`

## Context

Decision 0265 gave a program on Hyper-V its machine in one line and an adapter that comes
back by itself. Two things of it are still work for whoever writes the program: `run` gets
a list of the devices, and a device that is not in it blames the host after ten seconds;
and what the adapter gives are frames, with addresses, names and sockets put together by
hand. `net::machine` (decision 0261) has all of the latter on a PC and on the simulated
office. It lacks a board for Hyper-V.

The owner wants "a compositional layer that takes fine-grained protocol work and exposes
it with a refined mondern easy to consume API" (2026-12-26). The rest of this record is
Claude's reading.

## The programs

### A text for everybody at home

What somebody would start it for: to get a link, an address or a number from the phone to
the PC. The page has one text in a box. Whoever opens it sees the text and can put another
in its place. The virtual machine is there for nothing else, and has no Linux to keep up
to date.

```cpp
hv::board board(print); // throws on another hypervisor, and says what is missing
net::machine net(board, {.hostname = "clip"});
const auto wish = net::run(net, [&](auto& on) { return share_clipboard(on, board.vm()); });
```

The whole of it is in `hal/hyperv-board/examples/clipboard.hpp` and `clipboard_image.cpp`,
and `examples/clipboard/` boots it. `share_clipboard` is `web::serve` beside
`hv::shutdown_requested`: the image ends when somebody chooses "Shut Down" in Hyper-V
Manager, and the machine goes off as it has promised. The board and the network are locals
of a function and not `static`: an image runs no destructors of `static`s, and it is they
that say goodbye to the network and to the host.

The text comes from anybody in the network and is shown to everybody in it. So the page
puts it in as text and never as markup, makes a link of a piece of it only when that is an
address of `http` or `https`, and the program names the most that it takes
(`clipboard::most`). A test sends a script tag. The guide says first who can read and
write it: everybody in that network.

The console says `serving on http://clip.local/`. If the host takes the adapter away, the
page cannot be reached, the program runs on with its text, and the next adapter brings the
page back under the same name.

### The diary, without a list

```cpp
hv::machine vm;
hv::disk_controller controller(vm);
if (vm.run(write_diary(vm, controller, where, say)))
```

### A card alone

```cpp
while (const auto frame = co_await card.receive(stop)) // valid until the next receive
  print("a frame of %u bytes\n", static_cast<unsigned>(frame->size()));
```

## Decision

1. **A device tells its machine that it is there.** `hv::device` is a base class with the
   place in the machine's list and what the machine asks of a device: `poll_device`,
   `keep_going` (its own work beside the program), `give_back` (its end, before the leave)
   and `waits_in_vain` (whether the host was silent to it). Its constructor takes the
   `guest&`. So a device that can be started is one that the machine knows, and
   `run(program)` has no list. What a device's life may be:

   | The device is made | and destroyed | then |
   | --- | --- | --- |
   | before `run` | after it, before the machine | that is the usual life |
   | before the machine's end | after it | the machine's destructor panics: "make the machine first" |
   | before `run` | while `run` has it do work of its own, or stops it | a panic: "a device ends while run() works with it" |
   | in the program | in the program | the machine forgets it; what it shared with the host is the bus's until the leave. `kept_adapter` has work of its own, and panics as it is made: "make it before run()" |
   | in the program | after it | `run` stops it with the others |
2. **`storvsc` stays what it is**, the driver, for who has a bus and memory of his own.
   The device on a machine is `hv::disk_controller`, a `storvsc` and an `hv::device`. The
   constructor and the `start` that take a machine move there from `storvsc`. So a program
   that uses the driver alone, as hello-web does, pays nothing: by construction, not by a
   check.
3. **How a run ends is a type of its own**, `detail::run_end`: from how the program ended,
   whether a wish was granted, how the devices stopped and how the leave went, to what
   `run` gives, what `trouble()` says and how long the leave may take. It is a function of
   values, and its test is the table. `run`'s comment then says what a caller has to know,
   in a few lines.
4. **`guest` is a source of events** (`poll`, `wait`), and `run` is a task on the bus in
   `exec::run`. That task alone is `guest::on_bus(program)`, for who has a loop already.
5. **The board joins the bus when it is made and leaves it when it ends**, and between the
   two its adapter is kept. This is the hard place, and the alternatives are below. Its
   constructor waits for the host's answer, some milliseconds: so what is missing is
   thrown where the board is made, and `board.vm().first(...)` works from the first line
   of the program on. Its destructor stops the devices and leaves, with `run`'s bounds.
6. **The adapter lies in the board.** `make_card` gives `net::machine` a handle to it,
   which can be moved. When the handle ends, the frames that it was given are back in the
   network's pool. The handle waits a second for the host to send them; then the board
   leaves the bus, so that the host forgets them. That leave has its whole time, up to
   100 s, also when the host was silent before: `run` hurries only a leave that brings
   nobody's memory back (decision 0265). So a machine that is told to shut down while its
   host is dead may stay up that long; Hyper-V turns such a machine off by itself. A host
   that keeps the frames even so is a panic that says so.

   What must be true before a network begins: the machine is on the bus, and its adapter
   and the host owe each other nothing, or the host may still answer in time. So
   `kept_adapter` says how it stands with the host: settled, under way, or in vain, which
   is an answer that did not come or memory that the host kept. An adapter under way since
   the last network gets a second. What is in vain ends with a leave alone, and then the
   machine joins again. The first network waits for nothing: its host has just been met.
7. **A card's hardware address may change.** The next adapter has another one, and a
   switch drops frames from an address that is not the adapter's. `net::machine` looks at
   it with the cable: the stack, the DHCP client and the machine's way to itself take the
   new address, and until that look nothing goes out. The DUID of the DHCPv6 client is
   made from the first address and stays (RFC 8415 11), and a name is asked for again and
   announced, as after a cable that was put in (RFC 6762 8.4). A card says at compile time
   that this can happen (`changing_card`), and a board without such a card has not a byte
   of it.
   - With the same address, and within `cable_patience`, open connections go on, as with a
     cable that was out. With another one the machine is another computer to the DHCP
     server: what is open ends with `connection_aborted`, and the name and the listeners
     go on.
8. **`kept_adapter::receive(stop)`** gives a view of the frame in a buffer of the card's
   own, valid until the next one: a page from the machine at the first call. Empty
   when stopped. Who receives into leases does not have it.
9. **A new component**, hyperv-board in `hal/`, with `hv::board` in
   <vtr/hyperv_board/board.hpp> and, for a desk and for tests, `hv::testing::board` on a
   simulated host whose switch is on the cable of `net::testing::office`. `hyperv` alone
   stays without a network stack.
10. **Two loops.** The bus and the drivers have the machine's executor, the network and
    its program the board's, and a poll of the board turns the other. `net::run` waits up
    to 10 s for detached coroutines that sleep, and tells of them; the driver's keepalive
    and the stay on the bus always sleep, and on one loop it could not tell them apart.
    What the board waits for when a network or the board itself ends turns the machine's
    loop alone, so no coroutine of the program goes on when its network is gone. A
    coroutine that waits for the bus itself (a disk, `shutdown_requested`) and was
    detached can still go on then. The program ends such a wait itself, by
    `exec::when_any` or a scope's token, and a board that ends while one is left panics
    with that sentence. The alternative, that the board's end is an answer to the wait
    ("not asked"), was not taken: a program that spawned the wait would still never
    return, since `net::run` waits for it and the board ends only after that. The price:
    an executor in the board, 176 bytes with what goes with it, and its turn.
11. **Who visits the machine in a test is a neighbor of the office**:
    `office.add_neighbor("anna").ask("clip.local", 80, words)` finds the server by its
    name, says the words and gives all that it says until it hangs up, or nothing after
    two seconds. It knows no protocol above TCP: what a browser would send stands in the
    test.
12. **"Shut Down" is also a token, `board.off()`** (why, and what else was possible:
    decision 0271 item 11). What listens is a device of the machine (item 1) that the
    first call makes. So it listens again by itself after a leave and a join, and a board
    without it has a null pointer. Beside a `shutdown_requested` of the program's own one
    of the two hears of the wish late, as two waits for it always did.
13. **The board tells the person at the machine why there is no adapter**, with the place
    in Hyper-V Manager that cures it: once for each cause, and once when there is one
    again. While the adapter is being started, it says nothing. Each board pays some
    0.9 KB of an image for it; the alternative, an option, would be off for those who need
    it, since whoever looks at a machine without a network has not read of the option.

### The three questions

| | allocates | its coroutines | errors |
| --- | --- | --- | --- |
| `hv::board` | what `machine` and `kept_adapter` take: 4 pages, and 464 while there is an adapter | the session's, taken as it is made | the constructor throws, with the reason as a text; afterwards a cable that is out |
| `net::machine` on it | as on any board | as on any board | `net::connect` says `no_cable`, `no_address`, ... |
| `card.receive(stop)` | one buffer, at the first call | none | throws as the other `receive` |
| `vm.run(program)` | as before; no array of devices | as before | as before |

Sizes in bytes are in the README of `hyperv-board` ("Limits and frames").

## Alternatives

- **`net::run` inside `vm.run`**, or a `run` of the board's. The program would be another
  one than on Linux, and there would be two ends, each with a rule for who wins.
- **The board joins with the first `net::run` and leaves with its last.** `net::machine`
  would need words for a board that comes and goes; a disk on the same bus would end with
  the network; and a second `net::run` would join again.
- **A check in `start` that `run` has the device**, as `kept_adapter` has it. It finds the
  mistake at run time, and the list stays.
- **The registration in `storvsc` itself.** Some 32 bytes in each controller and a branch
  in its destructor, also for a program that has no machine.
- **One loop, and a card that says that its timers never end.** `net::run` then waits for
  no detached coroutine and tells of none, and one that sleeps goes on in the board's
  destructor, when its network is gone.
- **The first adapter's address kept for all**: Hyper-V lets it pass only with "Enable MAC
  address spoofing", which is off.
- **A visitor of its own beside `neighbor`** (item 11), as the clipboard's examples had.
  It would be a second machine with a name, whose number and whose going home the test
  sees to; the office does both for a neighbor. One that speaks HTTP would tie the office
  to a protocol, and `web::testing::caller` asks a server without an office.

## Left out

- The disk under the text: a restart forgets it, and the page says so.
  `hv::disk_controller` beside the board is possible, and `storage` on it is a step of its
  own.
- https and a password. The page is http, for whoever is on the network, and the guide
  says it first.
- hello-web's own adapter and boot stay as they are (the Linux lead's).
- `hv::run_machine("clip", program)`, for the lines that the clipboard's image has around
  its program. Three images on Hyper-V were written down with it and without: the
  clipboard, one without a network, and one that writes to its disk after the network's
  goodbye. The call fits the first alone, saves it five lines, and hides that a wish to
  restart or a failure has to be answered. What all images share, on every board, is the
  `catch` that prints and the restart: a matter of the platform's start, which calls the
  program.

## Consequences

- A guide's reader writes `hv::disk_controller` where it said `hv::storvsc`.
- An indirect call for each device in each turn of the loop, in place of an inlined one,
  for who has a machine.
- A program whose network fails for good because the host is silent waits for it; only the
  next `net::machine` joins the bus again.

## Evidence

On the simulated host: `hyperv_board_test`, `hyperv_board_silence_test`,
`hyperv_board_random_test`, `clipboard_day_runs` and `hyperv_board_clipboard_test`; the
page in a headless browser: `hyperv_board_clipboard_page_test`; the image in QEMU, whose
own Hyper-V interfaces have no network adapter: `clipboard_qemu`, and
`clipboard_elsewhere_qemu` without them. On a real Hyper-V, 2026-12-27, Windows build
26300: `clipboard_uefi` with its page, its text and its 421, and another adapter in the
place of the first. Not tried there: "Shut Down", `clip.local` looked up from Windows, two
clients at once.
