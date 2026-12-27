# desk-board: a device's program on your own Linux computer first

You write the program of a thing with a network cable: a plant pot, a lamp, a scale.
There is no operating system in it, and perhaps no board on your desk yet. With this
library the program runs on your Linux computer as it will run in the thing. It has a
network card of its own, gets its address from a real DHCP server, and has a cable that
you can pull. When it moves to its board, nothing in the device's part changes, and in
`main` the line with the board. A program that stays on Linux
does not need this: `net::run` uses the system's network there, as
[`web-server`'s guide](../../../libraries/net/web-server/USAGE.md) shows.

Two things to know first. Ctrl-C is the device's switch, so a `desk::board` takes Ctrl-C
and `kill` for the whole process, and gives them back when it goes. And it is a desk, not
a fast path: Linux copies each frame, and the program copies it once more.

## A first program

A plant pot that says whether it is thirsty, and that you can water from anywhere at home.
This is its `main` on the desk:

<!-- example: examples/plant_pot_first.cpp -->
```cpp
// The plant pot on your desk: its network cable ends in Linux, as the device tap0.
#include "plant_pot.hpp"

#include <vtr/desk/board.hpp>

int main() try {
  vtr::desk::board board("tap0");
  run_plant_pot(board); // until Ctrl-C
  return 0;
} catch (const vtr::failure&) { // no such device, or it is down: the board has said so
  return 1;
}
```

This is the pot. It knows nothing of the desk:

<!-- example: examples/plant_pot.hpp -->
```cpp
// A plant pot in the network: it says whether it is thirsty, and it can be watered.
// plant_pot_first.cpp is its main on a desk, and plant_pot_image.cpp the one on its board.
#pragma once

#include <string_view>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/serve.hpp>

namespace web = vtr::web;

struct plant_pot {
  int water = 20; // percent: a real pot asks its sensor
};

inline std::string_view look(const plant_pot& pot) {
  return pot.water < 30 ? "I am thirsty\n" : "I am fine\n";
}
inline web::no_content_t pour(plant_pot& pot) { // and turns on its pump
  pot.water = 60;
  return web::no_content();
}
struct pot_api : web::routes<web::get<"/", look>, web::put<"/water", pour>> {};

// The whole device, on any board, until the board is switched off.
void run_plant_pot(auto& board) {
  plant_pot pot;
  vtr::net::machine net(board, {.hostname = "pot"});
  vtr::net::run(net, [&](auto& on) {
    return web::serve<pot_api>(on, pot, web::port{80}, web::from_everywhere{}, web::found_as{"pot"},
                               board.off());
  });
}
```

In this repository `tools/check.py build -p linux-gcc plant_pot_first` builds it, in
`build/linux-gcc/vtr/desk-board`. Here are a good day, one on which somebody deletes the
device under it, and a computer that has no such device. `tap0` is a network interface of
Linux whose cable goes to your program, and `dnsmasq` is a DHCP server as routers have it:

<!-- output: examples/plant_pot_first.out -->
```text
$ unshare -rn
# ip tuntap add dev tap0 mode tap
# ip address add 10.0.0.1/24 dev tap0
# ip link set tap0 up
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -p 0 -i tap0 -F 10.0.0.50,10.0.0.99 2> server.log &
# sleep 1
# ./plant_pot_first 2>&1 &
pot.local waits for a network
serving on http://10.0.0.94:80/
serving on http://pot.local/
# curl -s 10.0.0.94
I am thirsty
# curl -s -X PUT 10.0.0.94/water
# curl -s 10.0.0.94
I am fine
# kill %2
# grep -o DHCPRELEASE.* server.log
DHCPRELEASE(tap0) 10.0.0.94 02:d0:ac:07:ef:fc
$ unshare -rn
# ip tuntap add dev tap0 mode tap
# ip address add 10.0.0.1/24 dev tap0
# ip link set tap0 up
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -p 0 -i tap0 -F 10.0.0.50,10.0.0.99 2> server.log &
# sleep 1
# ./plant_pot_first 2>&1 &
pot.local waits for a network
serving on http://10.0.0.94:80/
serving on http://pot.local/
# ip link del tap0
there is no tap0. Make it: ip tuntap add dev tap0 mode tap; ip link set tap0 up
# ip tuntap add dev tap0 mode tap
tap0 is down. Turn it on: ip link set tap0 up
# ip address add 10.0.0.1/24 dev tap0
# ip link set tap0 up
tap0 is back
# curl -s 10.0.0.94
I am thirsty
$ unshare -rn
# ./plant_pot_first 2>&1
there is no tap0. Make it: ip tuntap add dev tap0 mode tap; ip link set tap0 up
```

- **The switch is Ctrl-C, or `kill`.** The pot then gives its address back, and the server
  notes the `DHCPRELEASE`. That takes a moment, or some seconds while the address is still
  being checked or somebody has begun to ask. A second Ctrl-C ends the program at once.
- **What is wrong with the device is said with the command that cures it.** At the start
  it ends the program; later the program waits, and goes on by itself.
- **Ask at the address that your program prints.** It stays the same from start to start,
  since the card's hardware address follows from the device's name; a device with another
  name than `tap0` has another one.
- **`pot.local` works where your computer looks up `.local` names,** which is outside of
  `unshare`, and from the other machines there.

In `unshare -rn` you are alone in a network without rights. It goes when all that you
started there has ended, so type `kill %1` for `dnsmasq` before you leave. To see the pot
in your browser, type the same lines outside of it: with `sudo` before `ip` and `dnsmasq`,
and with `user $USER` after `mode tap`, so that the program itself needs no `sudo`. Take
addresses that your own network does not use.

A pot that also does something by itself, as a pump that stops after a minute, runs that
beside the server: [`web-server`'s
kettle](../../../libraries/net/web-server/USAGE.md#go-on-with-your-own-work-meanwhile)
does. Give its `when_any` the token `board.off()` first.

The pot is linked with `vtr::desk-board`, `vtr::net-config` and `vtr::web-server`, and its
test further down with `vtr::net-config-testing`.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Move it to its board

The line with the board is another one, and all of `plant_pot.hpp` is as it was. This is
the pot on a PC that has nothing else on it, neither Linux nor a disk with files:

<!-- example: examples/plant_pot_image.cpp -->
```cpp
// The plant pot on a PC that has nothing else on it. examples/plant-pot boots it.
#include "pc_board.hpp"
#include "plant_pot.hpp"

int vtr::platform::app_main() noexcept try {
  static pc_board<vtr::e1000::e1000e_chip> board; // one with an Intel network card
  run_plant_pot(board);                           // until the power is off
  return 0;
} catch (const vtr::failure& failed) { // no such card
  print("%s\n", failed.what());
  return 1;
}
```

An image begins in `app_main` instead of `main`, and prints a failure itself. When it
boots, its serial line says this, and an IPv6 address in the network where there is one:

<!-- expected: ../../../examples/plant-pot/CMakeLists.txt#plant_pot_qemu -->
```text
pot.local waits for a network
serving on http://10.0.2.15:80/
serving on http://pot.local/
```

[`examples/plant-pot`](../../../examples/plant-pot/README.md) builds that image and boots
it in QEMU. For a thing of your own, copy its `CMakeLists.txt` of a few lines into a
folder beside it, with your names, and add the folder to the repository's own
`CMakeLists.txt`. `pc_board` is a file of
[`examples/fridge`](../../../examples/fridge/pc_board.hpp), 60 lines that say what a PC
has: its clock, its interrupts, its random numbers and an Intel network card. On a PC with
another card it prints which one it needs and which ones are there. A board of your own is
such a class, and it needs an `off()` too: the token of its switch, or `{}` when the
switch cuts the power.

### On Hyper-V

The same pot as a virtual machine of Windows' Hyper-V. Its board comes with a library,
[`hyperv-board`](../../hyperv-board/USAGE.md):

<!-- example: examples/plant_pot_hyperv.cpp -->
```cpp
// The plant pot as a virtual machine of Hyper-V. examples/plant-pot makes its image.
#include "plant_pot.hpp"

#include <vtr/hyperv_board/board.hpp>
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept try {
  const auto say = [](std::string_view line) { // on the serial port
    write(line.data(), line.size());
    write("\n");
  };
  bool restart = false;
  {
    vtr::hyperv::board board(say);
    run_plant_pot(board); // until "Shut Down" in Hyper-V Manager
    restart = board.wants_restart();
  } // the host is told goodbye
  if (restart)
    reset();
  return 0;
} catch (const vtr::failure& failed) { // another hypervisor
  print("%s\n", failed.what());
  return 1;
}
```

- **"Shut Down" in Hyper-V Manager is its switch.** The pot tells the network goodbye and
  gives its address back, as on the desk after Ctrl-C.
- **The host may also want it to start again,** and has been told yes. `reset()` keeps
  that promise.
- **Without a network adapter it says what to do:**

<!-- expected: ../../../examples/plant-pot/CMakeLists.txt#plant_pot_hyperv_qemu -->
```text
no network: the host offers no network adapter. Add one in Hyper-V Manager: Settings, Add Hardware, Network Adapter
pot.local waits for a network
```

What the desk has and the board has not: a file system, `std::println`, threads. Keep them
out of the device's part, or behind a function that `main` gives it.

## Take the card alone

For a network stack of your own, or to see what goes over the cable, the card works
without the board. This tells of each frame that Linux sends to `tap0`; the loop is the
ring's:

<!-- example: examples/who_speaks.cpp#card -->
```cpp
int main() try {
  vtr::uring::ring ring;
  if (!ring.init())
    return 1; // this Linux gives no io_uring to this program
  vtr::desk::ctrl_c off(ring);
  vtr::desk::network_card card(ring, "tap0", {.tell = &print});
  const vtr::task<void> work = tell_frames(card, off.token());
  work.handle().resume();
  while (!work.handle().done())
    ring.wait(vtr::uring::monotonic_clock{}.now() + vtr::time::seconds(60));
  return 0;
} catch (const vtr::failure&) {
  return 1; // `print` has said why
}
```

<!-- output: examples/who_speaks.out -->
```text
$ unshare -rn
# sysctl -q net.ipv6.conf.default.disable_ipv6=1
# ip tuntap add dev tap0 mode tap
# ip address add 10.0.0.1/24 dev tap0
# ip link set tap0 up
# ./who_speaks &
# sleep 1
# ping -c 1 -W 1 10.0.0.9 | grep -o "1 packets.*received"
1 packets transmitted, 0 received
42 bytes of type 0806 to ff:ff:ff:ff:ff:ff
# kill %1
```

`network_card` has what a driver's card has (`io::packet_device`): `receive`,
`try_transmit`, `mac`, `link_up`. It prints nothing unless you give it a `tell`, and it
leaves the signals alone. `ctrl_c` is a class of its own. A program that has its own
Ctrl-C takes `desk::plain_board` in the place of `desk::board`, which is the same without
the signals.

## When it goes wrong

The board prints a line on stderr. `board_options::print` sends it elsewhere.

| It says | At the start | Later |
|---|---|---|
| `there is no tap0` | `error::no_device` | waits, and goes on with the next `tap0` |
| `tap0 is down` | `error::down` | waits |
| `another program has tap0: ... End it: kill 1234` | `error::taken` | waits |
| `tap0 is another user's` | `error::not_allowed` | waits |
| `tap0 is no TAP device`, `this Linux has no TAP devices` | `error::not_a_tap`, `error::no_tap` | waits |
| nothing: no io_uring here, as in some containers | `error::no_ring` | |

- **At the start each is thrown** as an `io_failure`, whose `what()` has the reason too.
- **Later the device's network sees a cable that is out.** Five seconds end nothing, and
  the pot answers at once when it is back. After twelve it asks for its address again and
  checks it, and answers after about six seconds more.
  [These are all the troubles tried](tests/README.md), with their times.
- **A server that comes late is found late:** a device asks at once, and then with longer
  and longer pauses. 40 seconds late made it another 25. Start the program again if you do
  not want to wait.
- **`ip link set tap0 carrier off`** is the cable pulled out, `carrier on` puts it back.
  The board says nothing of it, for it is no fault of the computer; the pot says after
  some ten seconds that it waits for a network. A program that starts puts the cable in.
- **A device made again has lost Linux's own address,** and with it the DHCP server's
  way. Give it the address again, as in the session above. It also has another hardware
  address, so the first answer may take five seconds, until the pot has noticed.
- **The device waits for a network for ever** when no DHCP server hears it. `dnsmasq`
  hears it on the interface that `-i` names, and a firewall on your computer may drop
  DHCP's UDP port 67.

## Testing your program

What needs an hour of real time takes none in `net-config-testing`'s office, which is a
board like the others. `plant_pot.hpp` runs in it as it is:

<!-- example: examples/plant_pot_hour.cpp -->
```cpp
// The same plant pot in an office that exists only in this program, where an hour takes no time.
// The DHCP server is off for the first hour, and Anna looks at the pot after it.
#include "plant_pot.hpp"

#include <cstdio>
#include <vtr/net_config/testing/neighbor.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>

namespace office_of = vtr::net::testing;
using vtr::time::seconds;

namespace {

constexpr const char* look_at_it = "GET / HTTP/1.1\r\nHost: pot.local\r\nConnection: close\r\n\r\n";

vtr::task<void> two_hours(office_of::office& office, office_of::neighbor& anna,
                          office_of::office_board& board) {
  co_await office.loop.sleep_for(seconds(3600));
  office.dhcp.now = office_of::manner::honest;
  co_await office.loop.sleep_for(seconds(600));
  const auto answer = co_await anna.ask("pot.local", 80, look_at_it);
  std::printf("Anna: %s", answer ? answer->substr(answer->find("\r\n\r\n") + 4).c_str() : "no\n");
  board.switch_off();
}

} // namespace

int main() {
  office_of::office office;
  office_of::neighbor& anna = office.add_neighbor("anna");
  office_of::office_board board(office);
  office.dhcp.now = office_of::manner::silent;
  office.loop.spawn(two_hours(office, anna, board));
  run_plant_pot(board);
  for (const std::string& line : board.told())
    std::printf("the pot: %s\n", line.c_str());
}
```

<!-- output: examples/plant_pot_hour.out -->
```text
Anna: I am thirsty
the pot: pot.local waits for a network
the pot: serving on http://10.0.0.50:80/
the pot: serving on http://pot.local/
```

Use the desk to meet what you did not think of: a real server, a real browser, `tcpdump
-i tap0`. Use the office for what has to be the same in each run: a server that is silent,
one that takes the address back, a cable that loses frames.
[`net-config`'s guide](../../../libraries/net/net-config/USAGE.md) has more of its days.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The pot runs on the desk and, as an image, in QEMU on x86-64 and AArch64. It has not run
on a board that you can touch, nor on a real Hyper-V: what is said of "Shut Down" was
tried on a simulated host.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `static pc_board<vtr::e1000::e1000e_chip> board; // one with an Intel network card`
  breaks 4: the board is a file to copy from another example. Wanted: a PC's board that
  comes with a library, as this one does.
