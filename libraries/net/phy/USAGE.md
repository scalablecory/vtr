# phy: is the cable in, and how fast is the link?

Between a network device and the cable sits a second chip, the PHY, or a part of the same
chip that behaves like one. It talks to the other end, settles on a speed, and knows
whether a cable is there. Your driver has to ask it, over two wires called MDIO, and has
to set its own side to what the PHY found. Until it does, a perfect driver sends into
nothing.

What a PHY has to answer is standardized, so one piece of code can ask most of them. This
is that code: it finds the PHY, lets it negotiate, reads the link, and follows it for as
long as your program runs. The bus is yours: a type with two functions.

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
#include <cstdio>
#include <vtr/phy/link_follower.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>

namespace phy = vtr::phy;

// `clock` has the time, and sleeps.
void bring_up(phy::mdio_bus auto& bus, auto& clock) {
  const auto address = phy::find_c22(bus);
  if (!address)
    return std::printf("no port: %s\n", phy::describe(address.error())), void();

  phy::link_follower port(phy::c22_phy(bus, *address));
  if (const auto link = port.wait_for_link(clock, vtr::time::seconds(5)))
    std::printf("%u Mb/s, %s duplex\n", link->mbps, link->full_duplex ? "full" : "half");
  else if (const auto why = port.trouble())
    std::printf("no link: %s\n", phy::describe(*why));
  else
    std::puts("no link after five seconds: is there a cable?");
}

// The bench: a clock that jumps, and a simulated bus.
struct jumping_clock {
  vtr::time::instant time{};
  vtr::time::instant now() const noexcept { return time; }
  void sleep_until(vtr::time::instant wake) { time = wake; }
};

int main() {
  phy::testing::sim_mdio bus;
  jumping_clock clock;
  bring_up(bus, clock); // nothing there

  bus.add_c22(3); // a gigabit PHY, and a gigabit switch at the other end
  bring_up(bus, clock);

  bus.c22p[3].lp.gig_fd = false; // an old switch
  bring_up(bus, clock);

  bus.set_cable(3, false);
  bring_up(bus, clock);
}
```

<!-- output: examples/phy_link.out -->
```text
no port: no PHY answered; it may have no power, be held in reset, or be at another address
1000 Mb/s, full duplex
100 Mb/s, full duplex
no link after five seconds: is there a cable?
```

`wait_for_link` offers every speed that the PHY has, and both ends then take the best that
they share. To offer less, say so: `phy::link_follower port(phy::c22_phy(bus, *address),
{.offer = {.mbps1000 = false}})`. A real PHY needs seconds for that, so it asks ten times a
second until the link is up or the time is over, and sleeps in between. The bus here is the
simulated one that comes with this library, with a PHY on it that is done at once. Your
network device needs `mbps` and `full_duplex` before it sends.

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
stuck: the management bus did not answer; its clock or its pins may be set up wrong
```

Two things to keep when you write yours:

- **Every wait has an end,** so a port that hangs is an error and not a program that
  stands still. And there is a wait before each access, not only after it: without the
  first, a device that finished late hands you the answer to the question before.
- **`timeout` means that your device did not finish.** An address where nobody answers is
  no error. It reads as ones in every bit; pass them on. `find_c22` takes them for an
  empty address and goes on to the next, up to 31.

## Follow the link

Cables get pulled. The PHY could tell by an interrupt, but not on every board, so a
`link_follower` asks once a second. `poll` returns the link when it is not what it was:

<!-- example: examples/phy_follow.cpp#follow -->
```cpp
phy::link_follower port(phy::c22_phy(bus, 3));
do {
  if (const auto link = port.poll(clock.now())) // it changed: tell the network device
    std::printf("%4lld s  %s, %u Mb/s\n", clock.seconds(), link->up ? "up" : "down", link->mbps);
} while (clock.sleep_until(port.next_deadline()));
```

The example lets everything happen to it that a link can go through:

<!-- output: examples/phy_follow.out -->
```text
   0 s  up, 1000 Mb/s
the cable is pulled
   3 s  down, 0 Mb/s
and put in again
   6 s  up, 1000 Mb/s
it is out for a moment, between two looks
   9 s  down, 0 Mb/s
  10 s  up, 1000 Mb/s
the bus hangs
it works again
the PHY loses its power
 200 s  down, 0 Mb/s
and has it again
 211 s  up, 1000 Mb/s
```

- **A cable that was out for a moment** is up again when the program looks. The PHY
  remembers that it was not, so the follower reports the drop first and the return a second
  later. That matters: the cable may lead to another network now.
- **A bus that hangs** costs its whole time limit for each question, 10,000 tries in the
  bus above. So the follower doubles the pause up to 64 seconds, and the program does not
  spend its life waiting. The price is that it can be a minute late: with the link, too,
  which counts as unchanged until the bus answers. If that is too long, give it
  `{.every = {.cap = 8}}`. `trouble()` says what went wrong at the last poll.
- **A PHY without power** answers with all ones. Read as a link state, that would be a
  perfect link, so it counts as absent and its link as down. When the PHY is back it has
  its defaults again, and the follower starts it anew, with your `offer`. If the power is
  back before the next poll, nobody notices.

In a program of tasks, one of them does this, and the others go on while it sleeps:

<!-- example: examples/phy_task.cpp#task -->
```cpp
vtr::task<void> watch(executor& ex, phy::mdio_bus auto& bus, vtr::io::cancel_token stop) {
  phy::link_follower port(phy::c22_phy(bus, 3));
  while (!stop.requested()) {
    if (const auto link = port.poll(ex.now()))
      std::printf("%2lld s  the link is %s\n", seconds(ex), link->up ? "up" : "down");
    (void)co_await ex.sleep_until(port.next_deadline(), stop);
  }
}
```

<!-- output: examples/phy_task.out -->
```text
 0 s  the link is up
 3 s  the program does something else
 3 s  the link is down
```

One poll takes about eight reads of 26 us each on a bus at the usual speed, and about twenty
when it starts the PHY. It stands still meanwhile, and allocates nothing. For several PHYs,
take one follower each.

## A 10 gigabit PHY

Faster PHYs have another set of registers, clause 45 of the same standard. Their class is
`c45_phy`, and its bus has two functions with one more argument, `read45` and `write45`:

<!-- example: examples/phy_ten_gig.cpp#port -->
```cpp
phy::c45_phy port(bus, address);
if (const auto link = port.status())
  std::printf("%s, %u Mb/s\n", link->up ? "up" : "down", link->mbps);
else
  std::printf("%s\n", phy::describe(link.error()));
```

<!-- output: examples/phy_ten_gig.out -->
```text
up, 10000 Mb/s
down, 0 Mb/s
no PHY answered; it may have no power, be held in reset, or be at another address
```

`status` finds out by itself, the first time, which parts this PHY has. A `link_follower`
takes a `c45_phy` as well.

Some PHYs of up to a gigabit have a few of these registers too, reached through the old
ones: `mmd_over_c22` makes one bus out of the other.

## When it goes wrong

Every function of a PHY returns a `std::expected` and none throws. `phy::describe(error)`
is the text. The errors are

- `bus`: the bus's function returned an error. Which one is not passed on.
- `absent`: nothing at this address, or a PHY without power, now or since the last call.
  Every function says this but the plain `read` and `write`.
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

It has no time in it: a negotiation is over when it starts, and when the cable comes back
too. `c22p[address].an_waits` puts the start off by so many reads, and `an_hangs` leaves
it without an end. The bus is `<vtr/phy/testing/sim_mdio.hpp>`, for tests only.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It has been tried against models and one of QEMU's devices, never against a chip. Try it
on yours with `identify()` first: a name that matches the data sheet means that the bus
works.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Vendor registers, PHY interrupts" breaks 4: many boards need one of a PHY's own
  registers set before its link works. Wanted: a place for that step, and the common ones
  done.
