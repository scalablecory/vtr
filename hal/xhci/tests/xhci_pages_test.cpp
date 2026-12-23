// The xHCI driver's memory: as much as the controller asks for and the devices need. Pages
// come when a device arrives and go back once the controller has disabled its slot; each
// step of an arrival, and of init, with no page or none the controller can reach; the most
// scratchpads, root ports and devices.
#include "fixture.hpp"

#include <array>
#include <memory>
#include <vector>

using namespace xt;

namespace {

constexpr std::uint64_t four_gib = 0x1'0000'0000ull;

// An interrupt IN pipe or an OUT one of an addressed device, on any endpoint: the driver
// configures it whether or not the function has it.
usb::pipe pipe_of(const usb::device& d, unsigned endpoint, usb::direction dir) {
  usb::pipe p = d.ep0;
  p.endpoint = static_cast<std::uint8_t>(endpoint);
  p.dir = dir;
  p.type = usb::transfer_type::interrupt;
  p.max_packet = 64;
  p.interval = 4;
  return p;
}

// Reads that stay on their rings, one for each pipe.
struct held_reads {
  struct item : usb::transfer {
    usb::pipe pipe{};
    bool done = false;
  };
  std::vector<std::unique_ptr<item>> items;
  item& submit(fixture& f, const usb::pipe& p) {
    auto& i = *items.emplace_back(std::make_unique<item>());
    i.pipe = p;
    i.p = &i.pipe;
    i.buffer = f.pool.try_acquire();
    if (p.dir == usb::direction::out)
      i.buffer.append(8);
    i.on_complete = [](usb::transfer& t) noexcept { static_cast<item&>(t).done = true; };
    f.drv.submit(i);
    for (int n = 0; n < 4; ++n)
      f.drv.poll(); // (the model moves no data: the transfer stays)
    return i;
  }
};

// A high-speed ECM function on a USB 2 port.
struct unit {
  unit() : fn(ecm_at(usb::speed::high)) { make_speed(fn, usb::speed::high); }
  ecm_model fn;
  usb::device dev;
};

// --- devices -----------------------------------------------------------------------------------

TEST_CASE("xhci: a device's pages go back when it leaves, however often it comes") {
  fixture f;
  REQUIRE(f.ok);
  const std::size_t start = f.pages.pages_held();
  for (int round = 0; round < 200; ++round) {
    unit u;
    f.dev.attach(usb2_port, &u.fn);
    REQUIRE(enumerate_on(f, usb2_port, 1, u.dev).has_value());
    CHECK(f.pages.pages_held() > start);
    if (round % 4 == 0) { // with more rings than its first pages hold
      held_reads reads;
      for (unsigned e = 1; e <= 8; ++e)
        reads.submit(f, pipe_of(u.dev, e, usb::direction::in));
      f.dev.detach(usb2_port);
      f.spin(5);
      for (const auto& i : reads.items)
        CHECK(i->done);
    } else {
      f.dev.detach(usb2_port);
      f.spin(5);
    }
    REQUIRE(f.pages.pages_held() == start);
    CHECK_EQ(f.dma.live(), 1);
  }
  CHECK_EQ(f.drv.stats().slots_disabled, 200u);
}

TEST_CASE("xhci: a device's pages stay until the controller has disabled its slot") {
  pipes f;
  waiting_read r(f);
  const std::size_t held = f.pages.pages_held();
  f.dev.hang_commands = true;
  f.dev.detach(f.port);
  f.spin(20);
  CHECK(!r.done);
  CHECK_EQ(f.pages.pages_held(), held);
  CHECK_EQ(f.dma.live(), 3);
  // Its context is still where the controller looks for it.
  CHECK(f.dma.reach(f.dev.dcbaap() + 8 * f.slot, 8, false) != nullptr);
  f.dev.release_commands();
  f.spin(5);
  CHECK(r.done);
  CHECK(f.pages.pages_held() < held);
  CHECK_EQ(f.dma.live(), 1);
}

TEST_CASE("xhci: a slot the controller could not disable keeps its pages until the halt") {
  pipes f;
  const std::size_t held = f.pages.pages_held();
  f.dev.halt_sticks = true;
  f.dev.fail_next[xhci::trb_type::disable_slot] = xhci::cc::trb;
  f.dev.detach(f.port);
  f.spin(5);
  REQUIRE(f.drv.wedged());
  CHECK_EQ(f.pages.pages_held(), held);
  f.dev.halt_sticks = false;
  f.drv.poll();
  CHECK(!f.drv.wedged());
  CHECK_EQ(f.pages.pages_held(), 0u);
}

TEST_CASE("xhci: a device that finds no pages is refused, and a later one is not") {
  // Refused by the allocator, by the domain, and for an address out of reach.
  for (const int why : {0, 1, 2}) {
    sim_xhci::options o;
    o.ac64 = false;
    fixture f(o, false);
    f.dma.place = 0x10000;
    f.init();
    REQUIRE(f.ok);
    unit first, second;
    f.dev.attach(5, &first.fn);
    f.dev.attach(6, &second.fn);
    REQUIRE(enumerate_on(f, 5, 1, first.dev).has_value());
    const std::size_t held = f.pages.pages_held();
    const long live = f.dma.live();
    const std::uint64_t low = f.dma.place;
    if (why == 0)
      f.pages.fail_after = 0;
    else if (why == 1)
      f.dma.refuse_static = true;
    else
      f.dma.place = four_gib - 4096; // its two pages end one past what 32 bits reach
    const auto refused = enumerate_on(f, 6, 2, second.dev);
    REQUIRE(!refused);
    CHECK(refused.error() == io::error::no_buffer_space);
    CHECK_EQ(f.drv.stats().no_slot, 1u);
    CHECK_EQ(f.pages.pages_held(), held);
    CHECK_EQ(f.dma.live(), live);
    f.pages.recover();
    f.dma.refuse_static = false;
    f.dma.place = low;
    // The one that was there goes on, and the other comes.
    REQUIRE(request(f, first.dev.ep0, usb::set_configuration(2), f.pool.try_acquire()).status);
    REQUIRE(enumerate_on(f, 6, 2, second.dev).has_value());
    CHECK(f.dev.running());
  }
}

TEST_CASE("xhci: an endpoint that finds no page for its ring is refused alone") {
  fixture f;
  REQUIRE(f.ok);
  unit u;
  f.dev.attach(usb2_port, &u.fn);
  REQUIRE(enumerate_on(f, usb2_port, 1, u.dev).has_value());
  const std::size_t held = f.pages.pages_held();
  held_reads reads;
  f.pages.fail_after = 0;
  // EP0 has a ring; five more are in the device's first pages.
  for (unsigned e = 1; e <= 5; ++e)
    CHECK(!reads.submit(f, pipe_of(u.dev, e, usb::direction::in)).done);
  auto& refused = reads.submit(f, pipe_of(u.dev, 6, usb::direction::in));
  REQUIRE(refused.done);
  REQUIRE(!refused.status);
  CHECK(refused.status.error() == io::error::no_buffer_space);
  CHECK_EQ(f.drv.stats().no_ring, 1u);
  CHECK_EQ(f.pages.pages_held(), held);
  CHECK_EQ(f.drv.running(), 5u);
  f.pages.recover();
  CHECK(!reads.submit(f, pipe_of(u.dev, 6, usb::direction::in)).done);
  CHECK_EQ(f.pages.pages_held(), held + 1);
  CHECK_EQ(f.drv.running(), 6u);
  f.drv.shutdown();
}

TEST_CASE("xhci: every endpoint of a device has a ring of its own") {
  fixture f;
  REQUIRE(f.ok);
  unit u;
  f.dev.attach(usb2_port, &u.fn);
  REQUIRE(enumerate_on(f, usb2_port, 1, u.dev).has_value());
  const std::size_t held = f.pages.pages_held();
  held_reads reads;
  for (unsigned e = 1; e <= 15; ++e)
    for (const auto dir : {usb::direction::in, usb::direction::out})
      REQUIRE(!reads.submit(f, pipe_of(u.dev, e, dir)).done);
  CHECK_EQ(f.drv.running(), 30u);
  CHECK_EQ(f.pages.pages_held(), held + 7); // 25 rings past the first six, four to a page
  // Each where no other is, in memory the controller was given.
  std::vector<std::uint64_t> at;
  for (unsigned dci = 1; dci < 32; ++dci) {
    const std::uint64_t ring = f.dev.dequeue(f.drv.slot_of(1), dci) / 1024;
    CHECK(f.dma.reach(ring * 1024, 1024, false) != nullptr);
    for (const std::uint64_t other : at)
      CHECK(other != ring);
    at.push_back(ring);
  }
  f.drv.shutdown();
}

TEST_CASE("xhci: a device more than the controller has slots is refused until one leaves") {
  sim_xhci::options o;
  o.slots = 2;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.slots_enabled_limit(), 2u);
  std::array<unit, 3> units;
  for (unsigned i = 0; i < 3; ++i)
    f.dev.attach(5 + i, &units[i].fn);
  REQUIRE(enumerate_on(f, 5, 1, units[0].dev).has_value());
  REQUIRE(enumerate_on(f, 6, 2, units[1].dev).has_value());
  const auto refused = enumerate_on(f, 7, 3, units[2].dev);
  REQUIRE(!refused);
  CHECK(refused.error() == io::error::no_buffer_space);
  CHECK_EQ(f.drv.stats().no_slot, 1u);
  f.dev.detach(5);
  f.spin(5);
  REQUIRE(enumerate_on(f, 7, 3, units[2].dev).has_value());
}

TEST_CASE("xhci: as many devices as there are USB addresses") {
  sim_xhci::options o;
  o.usb3_ports = 1;
  o.usb2_ports = 128;
  o.slots = 255;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.slots_enabled_limit(), 127u);
  std::vector<std::unique_ptr<unit>> units;
  for (unsigned i = 0; i < 128; ++i) {
    f.dev.attach(2 + i, &units.emplace_back(std::make_unique<unit>())->fn);
    f.spin(1);
  }
  for (unsigned i = 0; i < 127; ++i)
    REQUIRE(enumerate_on(f, 2 + i, static_cast<std::uint8_t>(i + 1), units[i]->dev).has_value());
  CHECK_EQ(f.dev.slots_in_use(), 127u);
  const auto refused = enumerate_on(f, 129, 1, units[127]->dev);
  REQUIRE(!refused);
  CHECK(refused.error() == io::error::no_buffer_space);
  for (auto& u : units)
    if (u != units.back())
      REQUIRE(request(f, u->dev.ep0, usb::set_configuration(2), f.pool.try_acquire()).status);
}

// --- root ports --------------------------------------------------------------------------------

TEST_CASE("xhci: a device works on each of 255 root ports") {
  sim_xhci::options o;
  o.usb3_ports = 128;
  o.usb2_ports = 127;
  o.ppc = true; // every port has to be powered
  fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.ports(), 255u);
  for (unsigned port = 1; port <= 255; ++port) {
    const usb::speed s = port <= 128 ? usb::speed::super : usb::speed::high;
    CHECK_EQ(f.drv.port_major(port), port <= 128 ? 3u : 2u);
    ecm_model fn(ecm_at(s));
    make_speed(fn, s);
    usb::device d;
    f.dev.attach(port, &fn);
    REQUIRE(enumerate_on(f, port, 1, d).has_value());
    CHECK(d.speed == s);
    CHECK_EQ(f.dev.slot(f.drv.slot_of(1)).root_port, port);
    f.dev.detach(port);
    f.spin(3);
    CHECK_EQ(f.dev.slots_in_use(), 0u);
  }
}

// --- init --------------------------------------------------------------------------------------

TEST_CASE("xhci: the controller gets as many scratchpads as it asks for") {
  // What is held: two pages, two more for the scratchpads' list, and the scratchpads.
  for (const auto& [asked, held] :
       {std::pair{0u, 2u}, std::pair{1u, 5u}, std::pair{31u, 35u}, std::pair{1023u, 1027u}}) {
    sim_xhci::options o;
    o.scratchpads = asked;
    fixture f(o); // (the model checks each page, and fails the start without them)
    REQUIRE(f.ok);
    CHECK_EQ(f.drv.scratchpads(), asked);
    CHECK(f.dev.running());
    CHECK_EQ(f.pages.pages_held(), std::size_t{held});
  }
}

TEST_CASE("xhci: init without pages gives back what it took, and works once there are some") {
  for (const std::size_t granted : {0u, 1u}) {
    sim_xhci::options o;
    o.scratchpads = 3;
    fixture f(o, false);
    f.pages.fail_after = granted;
    f.init();
    CHECK(!f.ok);
    CHECK(f.err == xhci::init_error::no_memory);
    CHECK(!f.drv.ready());
    CHECK_EQ(f.pages.pages_held(), 0u);
    CHECK_EQ(f.dma.live(), 0);
    f.pages.recover();
    f.init();
    CHECK(f.ok);
  }
}

TEST_CASE("xhci: a controller of 32 address bits is given nothing past 4 GiB") {
  // The first four pages end at 4 GiB: the scratchpad would be the first past it.
  for (const unsigned asked : {0u, 1u}) {
    sim_xhci::options o;
    o.ac64 = false;
    o.scratchpads = asked;
    fixture f(o, false);
    f.dma.place = four_gib - (asked == 0 ? 2 : 4) * 4096;
    f.init();
    CHECK_EQ(f.ok, asked == 0);
    if (asked != 0)
      CHECK(f.err == xhci::init_error::no_memory);
    CHECK_EQ(f.pages.pages_held(), asked == 0 ? 2u : 0u);
  }
  // One of 64 bits takes them there.
  sim_xhci::options o;
  o.scratchpads = 1;
  fixture f(o, false);
  f.dma.place = four_gib - 4 * 4096;
  f.init();
  REQUIRE(f.ok);
  unit u;
  f.dev.attach(usb2_port, &u.fn);
  CHECK(enumerate_on(f, usb2_port, 1, u.dev).has_value());
}

} // namespace
