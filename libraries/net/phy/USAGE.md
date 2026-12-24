# phy: is the cable in, and how fast is the link?

Between a network device and the cable sits a second chip, the PHY, or a part of the same
chip that behaves like one. It talks to the other end, settles on a speed, and knows
whether a cable is there. Your driver has to ask it, over two wires called MDIO, and has
to set its own side to what the PHY found. Until it does, a perfect driver sends into
nothing.

What a PHY has to answer is standardized, so one piece of code can ask most of them. This
is that code: it finds the PHY, lets it negotiate, reads the link, and notices when it
goes. The bus is yours: a type with two functions.

You could write this yourself in thirty lines from the data sheet, and it would work until
a cable is out for half a second, or the PHY loses its power and reads as a perfect link.
Those cases are what [Follow the link](#follow-the-link) is about. On Linux, the kernel
does all this.

| Where it works today | |
|---|---|
| QEMU's Cadence device (`xlnx-zcu102`), through [hal/cadence](../../../hal/cadence/README.md) | yes: its PHY is identified, and a web server's network runs behind it |
| Another PHY of 10 to 1000 Mb/s, on a board | not tried on any: only simulated ones |
| A 10 gigabit PHY | not tried: only simulated |
| A PC's network card | no need: its own driver does this |

A board may ask for more before the standard part works, a delay on some lines or a power
rail. That is in the PHY's data sheet, and not in here.

## A first program

This brings a port up, and works for any bus:

<!-- example: examples/phy_link.cpp -->
```cpp
// Brings an Ethernet port up: finds the PHY, lets it negotiate, waits for the link.
#include "sim_phy.hpp"
#include <cstdio>
#include <expected>
#include <vtr/phy/phy.hpp>

namespace phy = vtr::phy;

// What the link came up as; not `up` if there was none after five seconds (no cable?).
// `wait_ms` stands still for so many milliseconds.
std::expected<phy::link_status, phy::error> bring_up(phy::mdio_bus auto& bus, auto&& wait_ms) {
  const auto address = phy::find_c22(bus);
  if (!address)
    return std::unexpected(address.error());
  phy::c22_phy port(bus, *address);
  if (const auto started = port.start_autoneg(); !started)
    return std::unexpected(started.error());

  for (int tries = 0; tries < 50; ++tries) {
    const auto link = port.status();
    if (!link || link->up)
      return link;
    wait_ms(100);
  }
  return phy::link_status{};
}

void show(const char* what, const std::expected<phy::link_status, phy::error>& link) {
  if (!link)
    std::printf("%s: %s\n", what,
                link.error() == phy::error::absent ? "no PHY on the bus" : "the PHY failed");
  else if (!link->up)
    std::printf("%s: no link\n", what);
  else
    std::printf("%s: %u Mb/s, %s duplex\n", what, link->mbps, link->full_duplex ? "full" : "half");
}

int main() {
  phy::testing::sim_mdio bus; // a simulated bus, with a gigabit PHY at address 3
  const auto wait_ms = [](int) {};
  show("nothing there", bring_up(bus, wait_ms));

  bus.add_c22(3);
  show("a gigabit switch", bring_up(bus, wait_ms));

  bus.c22p[3].lp.gig_fd = false;
  show("an old switch", bring_up(bus, wait_ms));

  bus.set_cable(3, false);
  show("no cable", bring_up(bus, wait_ms));
}
```

<!-- output: examples/phy_link.out -->
```text
nothing there: no PHY on the bus
a gigabit switch: 1000 Mb/s, full duplex
an old switch: 100 Mb/s, full duplex
no cable: no link
```

`start_autoneg` offers every speed that the PHY has, and both ends then take the best that
they share. To offer less, say so: `start_autoneg({.mbps1000 = false})`. A real PHY needs
seconds for that, hence the loop. The bus here is the simulated one that this library's
tests use, with a PHY on it that is done at once. Your network device needs `mbps` and
`full_duplex` before it sends.

`c22` stands for clause 22 of the Ethernet standard, IEEE 802.3, which describes the
registers of PHYs of up to a gigabit. `find_c22` takes the first PHY that answers; with
several, `find_c22(bus, 4)` looks from address 4 on.

Link `vtr::phy`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Give it your bus

Most network devices have a register or two for this: write what you want to read, wait
until it is done, take the answer. This is the whole bus for a device with one such
register, whose model in the example is `network_device`:

<!-- example: examples/phy_bus.cpp#bus -->
```cpp
class my_mdio {
public:
  explicit my_mdio(network_device& device) : device_(&device) {}

  std::expected<std::uint16_t, phy::mdio_error> read(std::uint8_t address, std::uint8_t reg) {
    return access(address, reg, 0);
  }
  std::expected<void, phy::mdio_error> write(std::uint8_t address, std::uint8_t reg,
                                             std::uint16_t value) {
    if (const auto done = access(address, reg, 1u << 30 | value); !done)
      return std::unexpected(done.error());
    return {};
  }

private:
  std::expected<std::uint16_t, phy::mdio_error> access(std::uint8_t address, std::uint8_t reg,
                                                       std::uint32_t rest) {
    if (address > phy::max_address || reg > phy::max_c22_register)
      return std::unexpected(phy::mdio_error::bad_frame);
    if (const auto last = finished(); !last) // the one before, which we may have given up on
      return last;
    device_->write_management(1u << 31 | std::uint32_t{address} << 21 | std::uint32_t{reg} << 16 |
                              rest);
    return finished();
  }

  // Waits until the device has no access under way, and returns what the last one read.
  std::expected<std::uint16_t, phy::mdio_error> finished() {
    for (int tries = 0; tries < 10'000; ++tries) // an access takes 26 us or more
      if (const std::uint32_t v = device_->read_management(); (v & 1u << 31) == 0)
        return static_cast<std::uint16_t>(v);
    return std::unexpected(phy::mdio_error::timeout);
  }
  network_device* device_;
};
```

<!-- example: examples/phy_bus.cpp#use -->
```cpp
my_mdio bus(device);
if (const auto address = phy::find_c22(bus)) {
  const auto id = phy::c22_phy(bus, *address).identify();
  if (id)
    std::printf("PHY %u: maker %06x, model %u, revision %u\n", *address, id->oui, id->model,
                id->revision);
}
```

<!-- output: examples/phy_bus.out -->
```text
PHY 7: maker 005043, model 12, revision 2
stuck: the bus failed
```

Two things to keep when you write yours:

- **Every wait has an end,** so a port that hangs is an error and not a program that
  stands still. And there is a wait before each access, not only after it: without the
  first, a device that finished late hands you the answer to the question before.
- **`timeout` means that your device did not finish.** An address where nobody answers is
  no error. It reads as ones in every bit; pass them on. `find_c22` takes them for an
  empty address and goes on to the next, up to 31.

## Follow the link

Cables get pulled. The PHY could tell by an interrupt, but not on every board, so this
asks once a second:

<!-- example: examples/phy_follow.cpp#follower -->
```cpp
// Starts a PHY, asks it how its link is, and tells `on_change` when that is not what it was.
template <phy::mdio_bus Bus>
class follower {
public:
  follower(Bus& bus, std::uint8_t address, const phy::advertisement& offer = {})
      : bus_(bus), port_(bus, address), offer_(offer) {}

  // Call this once, then again after the seconds that it returns.
  std::uint32_t poll(auto&& on_change) {
    if (const auto id = port_.identify(); !id)
      return id.error() == phy::error::absent ? gone(on_change) : later();
    if (!started_ && !port_.start_autoneg(offer_))
      return later();
    started_ = true;
    const auto change = port_.link_changed();
    if (!change)
      return later();
    if (const auto id = port_.identify(); !id && id.error() == phy::error::absent)
      return gone(on_change); // while we asked: what it said means nothing
    pause_.answered();
    if (change->has_value())
      tell(**change, on_change);
    return pause_.interval;
  }

private:
  std::uint32_t later() { // the bus failed: ask less and less often, once a minute at last
    pause_.failed();
    return pause_.interval;
  }
  std::uint32_t gone(auto&& on_change) {
    // When the PHY comes back it has forgotten its link and what we set, so we do too.
    port_ = phy::c22_phy(bus_, port_.address());
    started_ = false;
    if (told_.up)
      tell({}, on_change);
    return later();
  }
  void tell(const phy::link_status& now, auto&& on_change) {
    told_ = now;
    on_change(now);
  }

  Bus& bus_;
  phy::c22_phy<Bus> port_;
  phy::advertisement offer_;
  bool started_ = false;
  phy::poll_backoff pause_;
  phy::link_status told_;
};
```

The example lets everything happen to it that a link can go through:

<!-- output: examples/phy_follow.out -->
```text
the cable is in
   0 s  up, 1000 Mb/s
the cable was out for a moment
   3 s  down, 0 Mb/s
   4 s  up, 1000 Mb/s
the bus hangs
  12 reads in two minutes
it works again
the PHY loses its power
 200 s  down, 0 Mb/s
and has it again
 214 s  up, 1000 Mb/s
```

- **A cable that was out for a moment** is up again when the program looks. The PHY
  remembers that it was not, and `link_changed` reports the drop first and the return at
  the next call. That matters: the cable may lead to another network now.
- **A bus that hangs** costs its whole time limit for each question, 10,000 tries in the
  bus above. `poll_backoff` doubles the pause up to 64 seconds, so the program does not
  spend its life waiting. The price is that it can be a minute late: with the link, too,
  which counts as unchanged until the bus answers. If that is too long, set
  `pause_.cap = 8`. If a wrong "up" is worse for you than a wrong "down", report `down`
  in `later()`.
- **A PHY without power** answers with all ones. Read as a link state, that is a perfect
  link. So the program asks for its name, `identify`, before and after. When the PHY is
  back it has its defaults again, so the program starts it anew, with your `offer`. It
  asks an absent PHY less and less often as well.

One poll takes about twelve reads of 26 us each on a bus at the usual speed. The functions
stand still meanwhile, and allocate nothing. For several PHYs, take one `follower` each.

## A 10 gigabit PHY

Faster PHYs have another set of registers, clause 45 of the same standard. Their class is
`c45_phy`, and its bus has two functions with one more argument, `read45` and `write45`:

<!-- example: examples/phy_ten_gig.cpp#port -->
```cpp
phy::c45_phy port(bus, 1);
// First: it finds out which parts this PHY has.
if (const auto id = port.identify(); !id) {
  std::puts(id.error() == phy::error::absent ? "no such PHY at address 1" : "the bus failed");
  return 1;
}
const auto show = [&] {
  if (const auto link = port.status())
    std::printf("%s, %u Mb/s\n", link->up ? "up" : "down", link->mbps);
  else
    std::puts("the bus failed");
};
show();
```

<!-- output: examples/phy_ten_gig.out -->
```text
up, 10000 Mb/s
down, 0 Mb/s
```

Do not leave out `identify`. Without it the object knows only of the PHY's first part, and
calls a link up that the other parts have not finished.

Some PHYs of up to a gigabit have a few of these registers too, reached through the old
ones: `mmd_over_c22` makes one bus out of the other.

## When it goes wrong

Every function returns a `std::expected` and none throws. The errors are

- `bus`: the bus's function returned an error. Which one is not passed on.
- `absent`: nothing at this address, or a PHY without power. Only `identify` and
  `find_c22` say this. All other functions take an empty address for a PHY that agrees to
  everything, with a gigabit link.
- `reset_timeout`: `reset()` was still not done after 100,000 reads, which is seconds.
- `unsupported`: the PHY does not have this. `force(1000, true)` is always that, since a
  gigabit over copper has to be negotiated. `start_autoneg` says it when you leave no
  speed that the PHY has.

No cable is not an error but a link that is not `up`.

What looks like a fault and is a setting: **one side forced, the other negotiating.** The
negotiating side then finds the speed but not the duplex, takes half, and packets get lost
under load. So use `force` only when both ends do.

A port can also stay down because the speeds that you offered are none that the other end
has. `status()` cannot tell that from a missing cable.

## Testing your program

`phy::testing::sim_mdio` is a bus with models of both kinds of PHY on it. Pull the cable
with `set_cable(address, false)` and set what the other end can do in `c22p[address].lp`.
`fail_from = 0` lets every access fail from now on, and `-1` ends that.
`c22p[address].present = false` takes the PHY's power, and `add_c22(address)` brings it
back with its defaults. [phy_link.cpp](examples/phy_link.cpp) and
[phy_follow.cpp](examples/phy_follow.cpp) do these things.

It has no time in it: a negotiation is over when it starts. After the cable came back a
real PHY negotiates by itself, and for this one your test calls `start_autoneg`. It is in
this library's `tests/sim_phy.hpp`, so a program outside this repository has to copy it.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It has been tried against models and one of QEMU's devices, never against a chip. Try it
on yours with `identify()` first: a name that matches the data sheet means that the bus
works.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `for (int tries = 0; tries < 50; ++tries) {` breaks 4: every program writes the wait for
  the first link. Wanted: `port.wait_for_link(clock, 5s)`, and one that a task can await.
- `if (const auto id = port_.identify(); !id)` breaks 5: a PHY that is gone looks like the
  best of links, and the caller has to know. Wanted: every function returns `absent`.
- `port_ = phy::c22_phy(bus_, port_.address());` breaks 4: when to ask next, what to make
  of a failure, and starting a PHY again are written by each program. Wanted: the class
  above, in the library.
- `if (const auto id = port.identify(); !id) {` breaks 5: with a 10 gigabit PHY, a call
  that is forgotten makes the next one wrong, not refused. Wanted: `status()` asks by
  itself the first time.
- `link.error() == phy::error::absent ? "no PHY on the bus" : "the PHY failed");` breaks 2:
  the errors have no text, and the bus's own reason is gone. Wanted: `describe(error)`.
- `#include "sim_phy.hpp"` breaks 4: the simulated bus is a file of the tests, out of reach
  for others. Wanted: `<vtr/phy/testing/sim_mdio.hpp>`.
- "Vendor registers, PHY interrupts" breaks 4: many boards need one of a PHY's own
  registers set before its link works. Wanted: a place for that step, and the common ones
  done.
