# hyperv-board: a network program as a virtual machine of its own

You have a small server for the network at home or in the office, and a PC with Hyper-V,
the hypervisor in Windows. You could install a Linux in a virtual machine and keep it up
to date for that one program. With this library the program is the virtual machine: it
boots by itself, has its address and its name in the network after some seconds, and
nothing else runs there. It is written as for Linux. What it opens, serves and asks is the
same code there.

- **On Windows or Linux itself you do not need it.** `net::run` uses the system's network
  there, as [`web-server`'s guide](../../libraries/net/web-server/USAGE.md) shows.
- **For a disk or the bare network card** take [`hyperv`](../hyperv/USAGE.md), on which
  this is built. Both go together: `board.vm()` is its machine.
- **On QEMU or KVM** the network card is another.
  [`examples/fridge`](../../examples/fridge/README.md) has a board for a PC.

The clipboard below has run on the Hyper-V of
[one PC](../../platforms/support/hyperv-x86_64.md), which also took its network adapter
away and gave it another.

## A first program

A clipboard for everybody in the network. On one computer somebody opens
`http://clip.local` and puts a text there, and on the others it is there to be copied.
This is the machine:

<!-- example: examples/clipboard_image.cpp -->
```cpp
// The clipboard of clipboard.hpp in an image, on the real hypervisor. examples/clipboard boots it.
#include "clipboard.hpp"

#include <vtr/core/failure.hpp>
#include <vtr/hyperv_board/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>

// `restart` is the platform's and does not return: vtr::platform::reset(). What this returns is
// what app_main returns, and then the machine is off.
int clipboard_machine(hv::board::print_line print, void (*restart)()) try {
  auto wish = hv::power_wish::off;
  {
    hv::board board(print);
    vtr::net::machine net(board, {.hostname = "clip"});
    wish = vtr::net::run(net, [&](auto& on) { return share_clipboard(on, board.vm()); });
  } // the network is told goodbye, and the host that nobody uses its bus
  if (wish == hv::power_wish::restart)
    restart();
  return 0;
} catch (const vtr::failure& failed) { // another hypervisor, or no memory
  print(failed.what());
  return 1;
}
```

And this is the program that it runs. Its page is a text in
[`clipboard_page.hpp`](examples/clipboard_page.hpp).

<!-- example: examples/clipboard.hpp -->
```cpp
// A clipboard for everybody in a network: a page, http://clip.local, on which one computer puts a
// text and the others take it. It runs on a virtual machine that has nothing else on it
// (clipboard_image.cpp), and on a simulated one (clipboard_day.cpp).
#pragma once

#include "clipboard_page.hpp"

#include <cstddef>
#include <string_view>
#include <variant>
#include <vtr/exec/when_any.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/json/bounded.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/html.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/serve.hpp>

namespace hv = vtr::hyperv;
namespace web = vtr::web;

struct clipboard {
  static constexpr std::size_t most = 32 * 1024; // bytes of a text
  vtr::json::bounded<char, most> text;           // the last one that somebody put there
};
struct note {
  std::string_view text;
  static constexpr auto json = vtr::json::members();
};

inline web::html page() { return web::html{clipboard_page}; }
inline note look(const clipboard& here) { return {here.text.view()}; }
inline web::status put(clipboard& here, const note& given) {
  if (!here.text.assign(given.text)) // too long
    return {413};
  return web::no_content();
}
struct clipboard_api
    : web::routes<web::get<"/", page>, web::get<"/text", look>, web::put<"/text", put>> {};

// Until somebody shuts the machine down, or wants it to start again.
vtr::task<hv::power_wish> share_clipboard(auto& net, hv::guest& vm) {
  clipboard here;
  const auto ended = co_await vtr::exec::when_any(
      [&](auto stop) { return hv::shutdown_requested(vm, stop); },
      [&](auto stop) {
        return web::serve<clipboard_api>(net, here, web::port{80}, web::from_everywhere{},
                                         web::found_as{"clip"}, stop);
      });
  co_return *std::get<0>(ended.value); // the server ends only when it is told to
}
```

- **`hv::board` is the virtual machine.** It greets the host when it is made and says
  goodbye when it is destroyed. Between the two it has the network adapter started. Make
  it first, so that the network goes before it does.
- **`net::machine` is its network:** an address from the router, IPv4 and IPv6, and names.
  `net::run` runs your program on it.
- **`print_line` is for the person at the machine.** It gets one line at a time, and where
  it goes is yours: here to the serial port.
- **Whatever keeps the machine from starting is thrown,** and `failed.what()` says it. An
  image has nobody else to print it, so print it before you return.
- **`shutdown_requested` is "Shut Down" in Hyper-V Manager.** The host has our yes when it
  returns, so the machine then goes off, or starts again. For a program that is to run on
  other boards too, `board.off()` is the same as a token, and `board.wants_restart()` says
  which of the two it was: [a plant
  pot](../linux/desk-board/USAGE.md#on-hyper-v) does it so.

[`examples/clipboard`](../../examples/clipboard/README.md) makes the image and says how to
start it.

Here is a day of it, on a simulated host. Ben looks at the page every two seconds, and
Anna puts a text there. After 30 seconds somebody takes the machine's network adapter
away, and ten seconds later adds another one. In the end somebody chooses "Shut Down":

<!-- output: examples/clipboard_day.out -->
```text
14 s, Ben: {"text":""}
15 s, Anna: it is there
16 s, Ben: {"text":"minutes: https://wiki.example/42"}
32 s, Ben: no answer
47 s, Ben: {"text":"minutes: https://wiki.example/42"}
switching off
the machine: clip.local waits for a network
the machine: serving on http://10.0.0.50:80/
the machine: serving on http://clip.local/
the machine: no network: the network adapter was taken away. Add one in Hyper-V Manager: Settings, Add Hardware, Network Adapter
the machine: there is a network adapter
the machine: clip.local waits for a network
the machine: serving on http://clip.local/
```

### Who can read it

Everybody in the network can read the text and change it, for there is no password, and it
travels as it is, without https. So it is for a link or a number, and not for a secret.
The guests of a Wi-Fi network are in it too, unless the router keeps them apart. A website
that somebody there has open is not: the server answers to its own name and to addresses,
and to no website's name that points to it. When the machine goes off, the text is gone.

A text comes from anybody and is shown to all, so the page treats it as one and never as
HTML. `<script>` is eight letters there. Links are made of what begins with `http://` or
`https://`, and of nothing else, and only where the address can be read: one with letters
from other alphabets or signs that turn the line around stays text. A text has at most
`clipboard::most` bytes, and a longer one is refused.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## When somebody takes the adapter away

A virtual machine's network adapter can be removed while it runs, and another one added.
Your program has no line for that. This is the day above, whose machine runs the same
`share_clipboard`:

<!-- example: examples/clipboard_day.cpp#day -->
```cpp
int main() {
  vtr::net::testing::office office;
  hv::testing::board board(office);
  auto &anna = office.add_neighbor("anna"), &ben = office.add_neighbor("ben");
  vtr::io::cancel_source evening;
  office.loop.spawn(put_once(anna, office.loop));
  office.loop.spawn(look_often(ben, office.loop, evening.token()));

  board.after(seconds(30), [&] { board.take_adapter(); });
  board.after(seconds(40), [&] { board.add_adapter(); }); // with another address
  board.after(seconds(70), [&] { board.power.ask(); });   // "Shut Down"

  {
    vtr::net::machine net(board, {.hostname = "clip"});
    const auto wish = vtr::net::run(net, [&](auto& on) { return share_clipboard(on, board.vm()); });
    std::puts(wish == hv::power_wish::off ? "switching off" : "starting again");
  }
  for (const std::string& line : board.told())
    std::printf("the machine: %s\n", line.c_str());
  office.finish(evening);
}
```

- **To your program it is a cable that was out.** `net.has_cable()` is false, and what
  waits for the network waits on.
- **The next adapter mostly has another hardware address.** To the network this is then
  another computer, with another IP address. The name moves there by itself. The open
  connections end with `errc::connection_aborted`, and the server goes on.
- **With the same address the connections go on** where they were, if the adapter is back
  before they give up.
- **Seven seconds after the new adapter Ben has his answer.** Most of it is the machine
  asking whether somebody else has its new address, as it has to.

### What it costs

- **Memory of the objects:** the board has 3.2 KB and `net::machine` on it 7.7 KB
  (x86-64, Clang 20). As locals of a function they go when it ends, and the network and
  the host are told. As `static`s they stay until the power goes, and nobody is told.
- **Pages:** what [`hyperv`](../hyperv/USAGE.md#what-it-allocates) says of the machine and
  its adapter, whose buffers are the largest part. Fewer:
  `hv::board board(print, {.receive_pages = 64})`.
- **Coroutine frames of the board's own:** 72 and 152 bytes, for as long as the machine is
  on the bus. The largest of the clipboard is its own: `share_clipboard` has the text in
  it, 33 KB.
- **The image** of the clipboard has 760 KB.

## When it goes wrong

The same image on a hypervisor that is not Hyper-V says so and ends:

<!-- expected: ../../examples/clipboard/CMakeLists.txt#clipboard_elsewhere_qemu -->
```text
not running on Hyper-V
```

- **The constructor throws** what [`hyperv`](../hyperv/USAGE.md#when-it-goes-wrong) does
  before a program: no Hyper-V, no bus, a host that is silent for ten seconds, no memory.
- **Without an adapter nothing is thrown.** The program waits for one, and the board
  prints why there is none and where in Hyper-V Manager to add or connect one, once for
  each cause. `board.adapter().why_gone()` has the cause for the program.
- **An adapter that fails is started again** by itself, after a second and then after
  longer pauses, up to a minute.
- **What went wrong while the machine left the bus** is printed, for the program is over
  by then.
- **A board that is in use panics** where it could only do harm: a second program on
  `board.vm().run(...)`, and a host that keeps the network's frames for good when the
  network ends.

## Testing your program

`hv::testing::board` is such a machine in a simulated office with a router, name servers
and neighbors, and takes no time: the 70 seconds above pass in a tenth of one. The program
is the same, and `clipboard_day.cpp` above is such a test.

- **Do to the machine what people do:** `board.take_adapter()`, `board.add_adapter()`,
  `board.power.ask()`, now or at a time with `board.after(...)`.
- **People come by its name:** `office.add_neighbor("anna").ask("clip.local", 80, words)`
  finds the machine as another computer does, and gives what it answers.
- **The network fails on request** as in [`net-config`'s
  guide](../../libraries/net/net-config/USAGE.md): a silent DHCP server, a name that
  another one has.
- **The host fails on request** as in
  [`hyperv`'s](../hyperv/USAGE.md#testing-your-program): `board.host` is that host.
- **What the machine printed** is in `board.told()`.
- **To test what your server answers,** you need no machine.
  [`web::testing::caller`](../../libraries/net/web-server/USAGE.md#testing-your-program)
  asks it on a network that the test makes up, as
  [this test](tests/hyperv_board_clipboard_test.cpp) does with a script in a text.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

All of it works on the simulated host, and the clipboard on one real Hyper-V. Nobody has
yet tried "Shut Down" or `off()` there, opened `clip.local` by its name, or had two
visitors at once.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `int clipboard_machine(hv::board::print_line print, void (*restart)()) try {` breaks 1:
  every image, on every machine, prints its failure and restarts by lines of its own.
  Wanted: a platform that prints what `app_main` throws, and restarts when it asks for it.
