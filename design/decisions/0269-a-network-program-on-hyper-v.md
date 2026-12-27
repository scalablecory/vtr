# 0269: A network program on Hyper-V in one object

- Status: proposed
- Date: 2026-12-27
- Phase: 12m (the item of `hyperv`)
- Governs: `hal/hyperv/`, `libraries/net/net-config/`

## Context

Decision 0265 gave a program on Hyper-V its machine in one line and an adapter that comes
back by itself. Two things of it are still work for whoever writes the program: `run` gets
a list of the devices, and a device that is not in it blames the host after ten seconds;
and what the adapter gives are frames, with addresses, names and sockets put together by
hand. `net::machine` (decision 0261) has all of the latter on a PC and on the simulated
office. It lacks a board for Hyper-V.

The owner wants "a compositional layer that takes fine-grained protocol work and exposes
it with a refined mondern easy to consume API" (2026-12-26). The rest of this record is
Claude's reading. The programs below are designs that no compiler has seen.

## The programs

### A text for everybody at home

What somebody would start it for: to get a link, an address or a number from the phone to
the PC. The page has one text in a box. Whoever opens it sees the text and can put another
in its place. The virtual machine is there for nothing else, and has no Linux to keep up
to date.

```cpp
// image.cpp: the clipboard as a virtual machine of its own.
int vtr::platform::app_main() noexcept try {
  static hv::board board{&print_line}; // throws on another hypervisor, and says what is missing
  static net::machine net(board, {.hostname = "clip"});
  clipboard clip;
  net::run(net, [&](auto& on) { return serve(on, clip, board.vm()); });
  return 0;
} catch (const failure& e) {
  print("%s\n", e.what());
  return 1;
}
```

```cpp
// clip.hpp: the program. The same on Linux, but for what stops it.
struct clipboard { std::string text = "nothing yet"; };

web::html page();                              // a box and two buttons, always the same
std::string_view read(const clipboard& clip);  // the page's script puts it into the box, as text
web::no_content_t write(clipboard& clip, ...); // the request's body, up to a few KB

struct clip_api : web::routes<web::get<"/", page>, web::get<"/text", read>,
                              web::put<"/text", write>> {};

task<void> serve(auto& net, clipboard& clip, io::cancel_token stop) {
  return web::serve<clip_api>(net, clip, web::port{80}, web::from_everywhere{},
                              web::found_as{"clip"}, stop);
}
```

The image ends when somebody chooses "Shut Down" in Hyper-V Manager: `serve(on, clip,
board.vm())` stops the server at `hv::shutdown_requested`, and the machine goes off as it
has promised.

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
   place in the machine's list and what the machine asks of a device: `poll`, `keep` (its
   own work beside the program), `stop`, `host_silent`. Its constructor takes the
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
   network's pool; a host that keeps them although it was told to go is a panic that says
   so.
7. **A card's hardware address may change.** The next adapter has another one, and a
   switch drops frames from an address that is not the adapter's. `net::machine` looks at
   it with the cable: the stack, the DHCP client and the machine's way to itself take the
   new address, and until that look nothing goes out. The DUID of the DHCPv6 client stays
   (RFC 8415 11), and a name is asked for again and announced, as after a cable that was
   put in (RFC 6762 8.4). A card says at compile time that this can happen
   (`changing_card`), and a board without such a card has not a byte of it.
   - With the same address, and within `cable_patience`, open connections go on, as with a
     cable that was out. With another one the machine is another computer to the DHCP
     server: what is open ends with `connection_aborted`, and the name and the listeners
     go on.
8. **`kept_adapter::receive(stop)`** gives a view of the frame in a buffer of the card's
   own, valid until the next one: a page or more from the machine at the first call. Empty
   when stopped. Who receives into leases does not have it.
9. **A new component**, hyperv-board in `hal/`, with `hv::board` in
   <vtr/hyperv_board/board.hpp> and, for a desk and for tests, `hv::testing::board` on a
   simulated host whose switch is on the cable of `net::testing::office`. `hyperv` alone
   stays without a network stack.

### The three questions

| | allocates | its coroutines | errors |
| --- | --- | --- | --- |
| `hv::board` | what `machine` and `kept_adapter` take: 4 pages, and 464 while there is an adapter | the session's, taken as it is made | the constructor throws, with the reason as a text; afterwards a cable that is out |
| `net::machine` on it | as on any board | as on any board | `net::connect` says `no_cable`, `no_address`, ... |
| `card.receive(stop)` | one buffer, at the first call | none | throws as the other `receive` |
| `vm.run(program)` | as before; no array of devices | as before | as before |

Sizes in bytes and frames come with the first build.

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
- **The first adapter's address kept for all**: Hyper-V lets it pass only with "Enable MAC
  address spoofing", which is off.

## Left out

- The disk under the text: a restart forgets it, and the page says so.
  `hv::disk_controller` beside the board is possible, and `storage` on it is a step of its
  own.
- https and a password. The page is http, for whoever is on the network, and the guide
  says it first.
- hello-web's own adapter and boot stay as they are (the Linux lead's).

## Consequences

- A guide's reader writes `hv::disk_controller` where it said `hv::storvsc`.
- An indirect call for each device in each turn of the loop, in place of an inlined one,
  for who has a machine.

## Evidence

None yet.
