# usb: keyboards, sticks and network adapters without an operating system

Plug a keyboard into a PC and it types. On a board with no operating system, plugging it
in does nothing. Somebody has to reset the port, give the device an address, read what it
says about itself, and then speak the language of its kind, all under time limits, because
a device may stop answering or be pulled out at any moment.

This library is that somebody. The same tasks run on a simulated port, where a test can
pull the plug, and on a board's USB controller.

## A first program

This says what is plugged in:

<!-- example: examples/usb_first.cpp -->
```cpp
// Says what is plugged into a simulated USB port.
#include "usb_meet.hpp"

#include <array>
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace usb = vtr::usb;

vtr::task<void> show(auto& host, vtr::exec::executor& time) {
  alignas(64) static std::array<std::byte, 4096> memory;
  static usb::device device;
  vtr::lease scratch = vtr::lease::borrow(memory);
  if (const auto met = co_await meet(host, time, device, scratch, {}); !met) {
    std::puts(met.error() == vtr::io::error::not_connected ? "nothing is plugged in"
                                                           : "it does not answer as it should");
    co_return;
  }
  const char* kind = usb::hid::find_keyboard(scratch.bytes())  ? "a keyboard"
                     : usb::msc::find_storage(scratch.bytes()) ? "a stick or a disk"
                                                               : "something else";
  std::printf("%04x:%04x is %s\n", device.descriptor.vendor, device.descriptor.product, kind);
}

int main() {
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  usb::testing::sim_host port;
  usb::testing::keyboard_model keyboard;

  vtr::exec::run(executor, show(port, executor), world, port);
  port.attach(&keyboard);
  vtr::exec::run(executor, show(port, executor), world, port);
}
```

<!-- output: examples/usb_first.out -->
```text
nothing is plugged in
0627:0001 is a keyboard
```

`meet` is what every device goes through first:

<!-- example: examples/usb_meet.hpp#meet -->
```cpp
// Waits up to two seconds for a device on the controller's own port, gives it address 1 and
// leaves in `scratch` what its first configuration offers. `device` and the memory of `scratch`
// stay where they are for as long as the device is used.
template <vtr::usb::host_controller Host>
vtr::task<vtr::io::result<void>> meet(Host& host, vtr::exec::executor& time,
                                      vtr::usb::device& device, vtr::lease& scratch,
                                      vtr::io::cancel_token stop) {
  const auto speed = co_await vtr::usb::reset_root_port(host, time, stop);
  if (!speed)
    co_return std::unexpected(speed.error());
  if (const auto known = co_await vtr::usb::enumerate(host, time, *speed, 1, scratch, device, stop);
      !known)
    co_return known;
  const auto read = co_await vtr::usb::read_configuration(host, time, device, 0, scratch, stop);
  if (!read)
    co_return std::unexpected(read.error());
  co_return vtr::io::result<void>{};
}
```

A device says about itself which kinds it can be, and `find_keyboard` and `find_storage`
look for theirs in what it said. Link `vtr::usb` and `vtr::executor`, and for the
simulated port `vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Any socket, and hubs

`meet` sees one device in the controller's own port. `usb::sockets` sees every device in
every socket, also behind hubs, as they come and go. It offers each one to the objects
that you give it. This one only wants to be told, since its `connected` returns nothing:

<!-- example: examples/usb_sockets.hpp#doorman -->
```cpp
struct doorman {
  void connected(vtr::usb::socket at, const vtr::usb::device& found,
                 std::span<const std::byte> configuration) {
    std::printf("%s in %s\n", vtr::usb::name_of(found, configuration), vtr::usb::text(at).c_str());
  }
  void disconnected(vtr::usb::socket at) {
    std::printf("nothing in %s\n", vtr::usb::text(at).c_str());
  }
  void failed(vtr::usb::socket at, vtr::io::error) {
    std::printf("the device in %s does not work\n", vtr::usb::text(at).c_str());
  }
};
```

`usb::stick` takes the first stick that comes, and the next when that one is gone:

<!-- example: examples/usb_sockets.hpp#together -->
```cpp
// The controller writes into these: make a `static` one.
template <class Host>
struct everything {
  vtr::paged_buffer_pool<> buffers{2048};
  doorman door;
  vtr::usb::stick<Host, vtr::exec::executor> stick;
  vtr::usb::sockets<Host, vtr::exec::executor, doorman, decltype(stick)> usb;

  everything(Host& host, vtr::exec::executor& time)
      : stick(host, time), usb(host, time, buffers, door, stick) {}

  vtr::task<void> run(vtr::exec::executor& time, vtr::io::cancel_source& stop) {
    co_await vtr::exec::when_any(stop, usb.run(stop.token()),
                                 keep_reading(stick, time, stop.token()));
  }
};
```

It is a block device like the one in [Read a stick](#read-a-stick). Each stick is a new
medium, so ask for it with `find_medium()` before the first request and after a failure:

<!-- example: examples/usb_sockets.hpp#reading -->
```cpp
// Reads whichever stick is plugged in, once a second.
template <class Stick>
vtr::task<void> keep_reading(Stick& stick, vtr::exec::executor& time, vtr::io::cancel_token stop) {
  alignas(64) static std::array<std::byte, 4096> memory;
  bool ready = false;
  while (co_await time.sleep_for(vtr::time::milliseconds(1000), stop)) {
    if (!ready) {
      const auto found = co_await stick.find_medium(stop);
      ready = found.has_value();
      if (ready)
        std::printf("reading the stick in %s\n", vtr::usb::text(stick.at()).c_str());
      continue;
    }
    try {
      const auto got = co_await stick.read_blocks(0, 1, vtr::lease::borrow(memory), stop);
      // got.buffer has the block, if got.status says so.
    } catch (const vtr::io_failure& failed) {
      std::printf("the stick: %s\n", failed.what());
      ready = false;
    }
  }
}
```

Here a hub has a keyboard and a stick, and after five seconds the stick is pulled out:

<!-- example: examples/usb_sockets.cpp#bench -->
```cpp
usb::testing::hub_model hub(4);
usb::testing::keyboard_model keyboard;
usb::testing::storage_model stick({.blocks = 65536});
hub.plug(1, &keyboard);
hub.plug(3, &stick);
port.attach(&hub);
vtr::io::cancel_source stop;
world.after(milliseconds(5000), [&] { hub.unplug(3); });
world.after(milliseconds(8000), [&] { stop.request_cancel(); });
vtr::exec::run(executor, all.run(executor, stop), world, port);
```

<!-- output: examples/usb_sockets.out -->
```text
a hub in socket 1
a keyboard in socket 1 of the hub in socket 1
a USB stick or disk in socket 3 of the hub in socket 1
reading the stick in socket 3 of the hub in socket 1
the stick: not connected
nothing in socket 3 of the hub in socket 1
```

**The first stick may be the wrong one**, for example the one that the PC was started
from. A third argument of `usb::stick` is a coroutine of yours that may read the stick and
says whether you meant it. `vtr/usb/stick.hpp` shows one.

- The numbers of the sockets are the controller's and the hubs'. No case has them printed
  on it, and a socket of USB 3 has two.
- `usb::sockets` has the controller to itself. Nothing else may call `meet` on it.
- A `usb::sockets` runs once. After a stop, make a new one.
- Each hub takes about 2 KB of coroutine frames and one buffer while it is plugged in.
- On a Raspberry Pi 3B the network is behind the same hub as the sockets.
  [`pi::network_socket`](../../../hal/raspberry-pi/USAGE.md#get-on-the-network) stands beside
  the keyboards in `usb::sockets`.

## A barcode scanner, or a keyboard alone

A barcode scanner is a keyboard that types a number and presses Enter. If scanners are all
that your program has on its USB, `usb::any_scanner` is the whole of it, in any socket:

<!-- example: examples/usb_scanner.cpp#scans -->
```cpp
// Shows each number that is scanned, until `stop`.
vtr::task<void> show_scans(auto& scanner, vtr::io::cancel_token stop) {
  std::array<char, 48> room;
  while (const auto line = co_await scanner.read_line(room, stop)) {
    if (line->good())
      std::printf("%.*s\n", static_cast<int>(line->text().size()), line->text().data());
    else
      std::printf("Please scan again: %s.\n", describe(line->why()));
  }
  co_await scanner.close();
}
```

The object lives as long as the program, and the controller goes to `run` as always:

<!-- example: examples/usb_scanner.cpp#start -->
```cpp
static usb::any_scanner scanner(port, time);
scanner.start();
vtr::exec::run(time, show_scans(scanner, stop.token()), world, port);
```

Two people scan at the same moment, and then one scanner is pulled out in the middle of a
number:

<!-- output: examples/usb_scanner.out -->
```text
1234
5678
Please scan again: a part of one was lost.
```

- **A number is whole, or you are told that there was one.** Each scanner has a line of
  its own until its Enter, so two never mix. Ask the person to scan again when `good()`
  says no; `why()` says what happened.
- **They may be asked without need,** or have scanned that one already. A program that
  counts keeps the numbers that it has, as the [parcel
  counter](../../../hal/raspberry-pi/USAGE.md#a-first-program) does.
- **After an Enter that was lost, scan the same code again,** and you have it. Another
  code is refused first, since it may be the rest of the one before; so is the same one,
  if it has five characters or fewer.
- **What nobody sees is counted:** `scanner.stats().faults`. If it grows for days, look at
  the cable.
- **`forget()`** throws away what was scanned while your program was busy.
- **Each `read_line` takes two small coroutine frames** from the heap while it waits, and
  each scanner and hub its own, and 2 KB, while it is plugged in.

`usb::any_keyboard` is the same for single keys: `start()`, `co_await keyboard.pressed()`,
`close()`. With a stick or a network beside them, take what follows.

## Read every keyboard

`usb::keyboards` is an object for `usb::sockets` that takes each keyboard, in any socket,
and gives you the keys of all of them in the order in which they were pressed:

<!-- example: examples/usb_typing.hpp#typing -->
```cpp
// Gives `put` each character that is typed on any keyboard, in any socket, until `stop`.
template <class Host>
vtr::task<void> typing(Host& host, vtr::exec::executor& time, vtr::buffer_pool& buffers,
                       void (*put)(char), vtr::io::cancel_token stop) {
  vtr::usb::keyboards keys(host, time, buffers);
  vtr::usb::sockets usb(host, time, buffers, keys);
  vtr::io::cancel_source end;
  vtr::exec::task_scope beside(time);
  beside.spawn(usb.run(end.token())); // meets who is plugged in, and tells who is gone

  while (const auto key = co_await keys.pressed(stop))
    if (key->ascii != 0)
      put(key->ascii);

  end.request_cancel();
  co_await beside.join();
  co_await keys.close(); // before `keys` ends
}
```

A keyboard may be pulled out and come back while `pressed` waits. It goes on, and gives
nothing back before `stop`.

The characters are those of a US keyboard, and Enter is `'\n'`. `key->usage` is the number
of the key, for another layout or for keys that are no character, those of the number pad
among them. `key->at` is the keyboard's socket. A key that is held down comes once, and
Caps Lock is a key like any other: repeating and shifting are your program's. When a key
is let go, nobody tells you here; `hid_keyboard.hpp` has that, for one keyboard.

512 keys wait while your program does something else, half a minute of somebody typing.
After that new ones are dropped, and `keys.stats().dropped` counts them. `keys` is 4.5 KB
large, and each keyboard takes a buffer and about 1.5 KB from the heap while it is
plugged in. Each `pressed` takes a small frame from the heap.

A program with a stick too gives both to `sockets`: `vtr::usb::sockets usb(host, time,
buffers, stick, keys);`.

## Keep a file on a stick

[`fat::drive`](../../storage/fat/USAGE.md) keeps files on `usb::stick`, whichever stick
that is. What is typed here, up to Enter, becomes a note on it, and Enter alone shows the
note that is there:

<!-- example: examples/usb_note.hpp#note -->
```cpp
constexpr const char* note_file = "/typed-note.txt"; // a name that only this program gives

// Whether a stick may have the note. The one that a PC was started from is plugged in too.
struct not_for_starting {
  vtr::task<bool> operator()(auto& disk, vtr::usb::socket) const {
    vtr::fat::drive drive(disk);
    co_return !co_await drive.holds("/EFI/BOOT/BOOTX64.EFI");
  }
};

// Until `stop`, or a line "bye".
vtr::task<void> take_notes(auto& keys, auto& stick, void (*print)(const char*, ...),
                           vtr::io::cancel_token stop) {
  vtr::fat::drive drive(stick, {.ours = note_file});
  std::array<char, 200> line; // what comes after that many is left out
  std::size_t length = 0;
  while (const auto key = co_await keys.pressed(stop)) {
    if (key->ascii != '\n') {
      if (key->ascii != 0 && length < line.size())
        line[length++] = key->ascii;
      continue;
    }
    const std::string_view typed(line.data(), length);
    if (typed == "bye")
      co_return;
    try {
      if (!typed.empty()) {
        co_await drive.keep(note_file, typed);
        print("saved\n");
      } else {
        std::array<char, line.size() + 1> memory{}; // print() wants a zero at the end
        const auto note = co_await drive.load(note_file, std::span(memory).first(line.size()));
        print("the note: %s\n", note ? note->data() : "there is none");
      }
      length = 0;
    } catch (const vtr::failure& failed) { // the line stays: put a stick in, and press Enter
      print("not done: %s\n", failed.what());
    }
  }
}
```

The two run beside `usb::sockets`:

<!-- example: examples/usb_note.hpp#all -->
```cpp
// The controller writes into these: make a `static` one.
template <class Host>
struct notepad {
  vtr::paged_buffer_pool<> buffers{2048};
  vtr::usb::keyboards<Host, vtr::exec::executor> keys;
  vtr::usb::stick<Host, vtr::exec::executor, not_for_starting> stick;
  vtr::usb::sockets<Host, vtr::exec::executor, decltype(keys), decltype(stick)> usb;

  notepad(Host& host, vtr::exec::executor& time)
      : keys(host, time, buffers), stick(host, time), usb(host, time, buffers, keys, stick) {}

  vtr::task<void> run(vtr::io::cancel_source& stop, void (*print)(const char*, ...)) {
    co_await vtr::exec::when_any(stop, usb.run(stop.token()),
                                 take_notes(keys, stick, print, stop.token()));
    co_await keys.close();
  }
};
```

Here a hub has a keyboard, a stick that starts a PC, and an empty one:

<!-- example: examples/usb_note.cpp#bench -->
```cpp
usb::testing::hub_model hub(4);
usb::testing::keyboard_model keyboard;
hub.plug(1, &keyboard);
hub.plug(2, &starter);
hub.plug(3, &empty);
port.attach(&hub);
world.after(seconds(3), [&] { type(keyboard, "\nmilk and bread\n\n"); });
world.after(seconds(10), [&] { hub.unplug(3); });
world.after(seconds(12), [&] { type(keyboard, "and eggs\n"); });
world.after(seconds(14), [&] { hub.plug(3, &empty); });
world.after(seconds(17), [&] { type(keyboard, "\n\nbye\n"); });
```

<!-- output: examples/usb_note.out -->
```text
the note: there is none
saved
the note: milk and bread
not done: no card or disk answers: see that it is in its place
saved
the note: and eggs
```

`not_for_starting` left the first stick alone. The other one was out when "and eggs" was
typed, and Enter saved it once the stick was back. A test types the same on QEMU's
Raspberry Pi, where the stick is on a hub
([`usb_note_pi.cpp`](examples/usb_note_pi.cpp)):

<!-- expected: ../../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_note_qemu -->
```text
saved
```

- **When `keep` returns, the note is safe,** and the stick may be pulled out. Pulled out in
  the middle, it has the old note or the new one.
- **A stick needs a FAT file system,** as those from a shop have. More than 32 GB come with
  exFAT, and are refused: [`vtr::any_drive`](../../storage/any-drive/USAGE.md) in place of
  `fat::drive` takes both. `drive.erase_and_format()` makes a file system, for a person who
  has said that the stick may be erased.
- `.ours` and the other calls: [`fat`'s guide](../../storage/fat/USAGE.md).

## Read a stick

Without `usb::sockets`, for a program with one port and no hub. A stick becomes an `io::block_device`, which has numbered blocks and no files:

<!-- example: examples/usb_stick.cpp#stick -->
```cpp
// The controller writes into these: make a `static` one.
template <class Host>
struct stick_port {
  stick_port(Host& host, vtr::exec::executor& time) : disk(host, time) {}
  alignas(64) std::array<std::byte, 4096> memory{}; // a block has 512 to 4096 bytes
  usb::device device;
  usb::msc::disk<Host, vtr::exec::executor> disk;
};

template <class Host>
vtr::task<vtr::io::result<void>> open_stick(Host& host, vtr::exec::executor& time,
                                            stick_port<Host>& on, vtr::io::cancel_token stop) {
  vtr::lease scratch = vtr::lease::borrow(on.memory);
  if (const auto met = co_await meet(host, time, on.device, scratch, stop); !met)
    co_return std::unexpected(met.error());
  const auto found = usb::msc::find_storage(scratch.bytes());
  if (!found)
    co_return std::unexpected(vtr::io::error::unsupported);
  co_return co_await on.disk.start(on.device, *found, stop);
}

// Says what is in block 0: a stick that a PC can use ends it with 55 aa.
template <class Host>
vtr::task<void> look(stick_port<Host>& on) try {
  const auto shape = on.disk.geometry();
  const auto got = co_await on.disk.read_blocks(0, 1, vtr::lease::borrow(on.memory));
  if (!got.status) {
    std::puts("another request runs");
    co_return;
  }
  const auto block = got.buffer.bytes();
  const bool marked = block[510] == std::byte{0x55} && block[511] == std::byte{0xaa};
  std::printf("%u MiB, %s\n",
              static_cast<unsigned>(shape.block_count * shape.block_size / (1024 * 1024)),
              marked ? "with a partition table or a file system" : "empty");
} catch (const vtr::failure& failed) {
  std::printf("no answer: %s\n", failed.what());
}
```

For files, `fat::drive` takes this disk as it takes `usb::stick`. **Writing blocks yourself
can lose data**, and four rules keep it:

- What was written after the last `disk.flush()` is gone when the stick is pulled out. A
  few sticks have no such command, and `flush()` returns well all the same;
  `disk.stats().sync_refused` counts that.
- When a flush throws, write again all that you wrote since the last good one, and then
  flush again. A second flush alone can succeed for data that is gone. The disk itself
  makes the next flush fail when the stick lost its power for a moment and says so, and
  once after you `start()` a stick while something was not flushed.
- Destroy the file system's volume before you `start()` another stick. Otherwise what the
  first one still had to write goes onto the second.
- A card that was exchanged in its reader can go unnoticed when the connection fails in
  that moment.

## Put it on a board

The same `typing`, on a Raspberry Pi 3 or Zero 2 W with no operating system:

<!-- example: examples/usb_pi.cpp#board -->
```cpp
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`. False: USB did not start.
bool typing_on_pi(vtr::exec::executor& time, hw::idle_source& idle, interrupt_source& interrupts,
                  void (*put)(char), vtr::io::cancel_token stop) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board); // the controller writes into it
  static vtr::paged_buffer_pool<> buffers{2048};
  try {
    usb.start(); // the firmware switches it on
  } catch (const vtr::failure& e) {
    hw::print("USB: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::run(time, typing(usb, time, buffers, put, stop), idle, interrupts, usb_line);
  usb.shutdown();
  return true;
}
```

QEMU has a model of the chip and of a keyboard, and a test types on it:

<!-- expected: ../../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_raspi3b_qemu -->
```text
guides: usb: vtr was typed
```

It has not run on a real Pi. What your start-up does before is in
[`raspberry-pi`'s guide](../../../hal/raspberry-pi/USAGE.md#put-it-on-the-pi), where
`board` and `usb_port` come from, and [a
demo](../../../platforms/aarch64-kernel/demo/guides_pi_demo.cpp) does it. Link
`vtr::raspberry-pi` and `vtr::aarch64` too. On the Zero 2 W the port is the small socket
marked USB, and the keyboard needs an adapter (OTG).

A PC's controller is `xhci::controller`, in [hal/xhci](../../../hal/xhci/USAGE.md), and
[hal/dwc2](../../../hal/dwc2/README.md) is on other chips than the Pi's too. A network
adapter is `usb::cdc::ecm_device`, and `cdc::supervisor` brings it back after it was gone.
On Linux and Windows the system has the ports, and there is no way to them here.

## When it goes wrong

`meet` and the `start` functions return an `io::error`:

- `not_connected`: nothing is plugged in, or no longer. A card reader without a card says
  the same.
- `timed_out`: it is there, and one request had no answer for 5 seconds.
- `unsupported`: it is not of this kind, or refused a request.
- `io_failure`: it answers, and the answers make no sense or do not arrive whole.
- `message_too_long`: it says more about itself than `scratch` holds.
- `canceled`: its token was requested.

**A stick's reads and writes throw** instead, as those of every block device do.
`failed.what()` says why, and `failed.code()` is for the program. Here the stick is pulled
out, and then a reader comes without its card:

<!-- example: examples/usb_stick.cpp#faults -->
```cpp
port.detach(); // pulled out
run(look(on));
stick.medium = false; // a card reader without a card
port.attach(&stick);
run(show(port, executor, on));
run(look(on));
```

<!-- output: examples/usb_stick.out -->
```text
ready
32 MiB, empty
32 MiB, with a partition table or a file system
no answer: not connected
no stick, or no card in it
no answer: not connected
```

A stick that hangs can hold a request for 30 seconds before it fails.

What no error tells you: that a keyboard is gone. `keys.pressed()` goes on waiting for the
others, and for the next one. `keys.count()` says how many there are, and an object like
`doorman` above, after `keys` in the list, hears of the rest.

## Testing your program

The simulated port takes the models of a hub, a keyboard, a stick and others, and lets go
of them when the test says so:

<!-- example: examples/usb_typing.cpp#bench -->
```cpp
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor time{vtr::time::clock_ref(clock)};
static usb::testing::sim_host port;
static vtr::paged_buffer_pool<> buffers{2048};

usb::testing::keyboard_model big, small;
usb::testing::hub_model hub(4);
hub.plug(1, &big);
hub.plug(2, &small);
port.attach(&hub);
world.after(milliseconds(1000), [&] {
  big.press(0x02, {0x0b}); // shift and H
  big.type(0x0c);          // I
});
world.after(milliseconds(1500), [&] { hub.unplug(1); });
world.after(milliseconds(2000), [&] { small.type(0x1e); }); // 1
world.after(milliseconds(2500), [&] { hub.plug(1, &big); });
world.after(milliseconds(4000), [&] { big.type(0x1f); }); // 2
```

<!-- output: examples/usb_typing.out -->
```text
H
i
1
2
```

The model presses keys by their number: a to z are 0x04 to 0x1d, 1 to 9 and 0 are 0x1e to
0x27, and Enter is 0x28.

Five seconds pass in no time. `sim_host` can also fail the next transfers, and the stick's
model can stall, lie about its status and break off in the middle.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Keyboards and sticks are objects that follow the sockets by themselves. A device of
another kind, by hand, is a long way, and each program walks it again. Nothing of it has
met a real board.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto speed = co_await vtr::usb::reset_root_port(host, time, stop);` breaks 1:
  three calls with nine arguments come before the first line about a device. Wanted:
  `const auto device = co_await usb::meet(host, time, stop);`.
- `beside.spawn(usb.run(end.token())); // meets who is plugged in, and tells who is gone`
  breaks 1: a program with a stick beside its keys ends two objects in the right order.
  Wanted: `sockets.close()`, which ends both.
- Held by the release check: `tests/hid_test.cpp`, `tests/recovery_test.cpp`.
