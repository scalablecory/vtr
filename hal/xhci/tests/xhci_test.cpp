// The xHCI driver against its register model (sim_xhci.hpp): initialization and its
// failures, the root ports (USB 2 and USB 3, speeds from the protocol capabilities),
// enumeration through Address Device, ECM over the controller (the shared packet
// contract) at super, high and full speed, transfer shapes (short packets, 64 KiB lines,
// ring wrap), endpoint reconfiguration when the device resets its toggles, hubs (route
// strings, hub slot fields, TT fields), the HID keyboard, and a re-enumeration after a
// port loss. Errors, cancellation and faults are in xhci_error_test.cpp.
#include "fixture.hpp"

#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/hub_path.hpp>

using namespace xt;

namespace {

// --- initialization ----------------------------------------------------------------------------

TEST_CASE("xhci: init programs the controller and starts it with interrupter 0") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.dev.running());
  CHECK_EQ(f.drv.ports(), 8u);
  CHECK_EQ(f.drv.slots_enabled_limit(), 8u); // limits<>, below the model's 32
  CHECK_EQ(f.dev.config_register(), 8u);
  CHECK(f.dev.dcbaap() != 0);
  CHECK((f.dev.usbcmd() & xhci::bits::cmd_inte) != 0);
  CHECK((f.dev.usbcmd() & xhci::bits::cmd_hsee) != 0);
  CHECK((f.dev.iman() & xhci::bits::iman_ie) != 0);
  CHECK_EQ(f.drv.context_bytes(), 32u);
  CHECK_EQ(f.drv.port_major(1), 3u);
  CHECK_EQ(f.drv.port_major(5), 2u);
  CHECK_EQ(f.dma.live(), 1); // the one static mapping
  CHECK_EQ(f.drv.ports_left_out(), 0u);
}

TEST_CASE("xhci: init says how many root ports it leaves out") {
  fixture f({.usb3_ports = 20, .usb2_ports = 15});
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.ports(), xhci::max_ports);
  CHECK_EQ(f.drv.ports_left_out(), 35u - xhci::max_ports);
}

TEST_CASE("xhci: an interrupt is raised for an event and poll acknowledges it") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(!f.dev.irq());
  ecm_model fn;
  f.dev.attach(usb2_port, &fn); // a port status change event
  CHECK(f.dev.irq());
  CHECK(f.drv.interrupt_pending());
  f.drv.poll();
  CHECK(!f.dev.irq());
  CHECK_EQ(f.drv.stats().port_changes, 1u);
}

TEST_CASE("xhci: init refuses what is not an xHCI controller, or has no 4 KiB pages") {
  sim_xhci::options o;
  o.version = 0x0300;
  fixture a(o);
  CHECK(!a.ok);
  CHECK(a.err == xhci::init_error::no_device);
  sim_xhci::options p;
  p.pagesize = 2; // 8 KiB only
  fixture b(p);
  CHECK(!b.ok);
  CHECK(b.err == xhci::init_error::unsupported);
}

TEST_CASE("xhci: init gives up on a reset or a start that never finishes") {
  {
    fixture f({}, false);
    f.dev.cnr_sticks = true;
    f.init();
    CHECK(!f.ok);
    CHECK(f.err == xhci::init_error::reset_timeout);
  }
  {
    fixture f({}, false);
    f.dev.hcrst_sticks = true;
    f.init();
    CHECK(!f.ok);
    CHECK(f.err == xhci::init_error::reset_timeout);
  }
  {
    fixture f({}, false);
    f.dev.halt_sticks = true; // never leaves HCHalted
    f.init();
    CHECK(!f.ok);
    CHECK(f.err == xhci::init_error::halt_timeout);
  }
}

TEST_CASE("xhci: init refuses memory the domain cannot map, or out of reach without AC64") {
  {
    fixture f({}, false);
    f.dma.refuse_static = true;
    f.init();
    CHECK(!f.ok);
    CHECK(f.err == xhci::init_error::no_memory);
  }
  {
    sim_xhci::options o;
    o.ac64 = false;
    fixture f(o, false);
    f.dma.offset = 0x1'0000'0000ull; // the domain's addresses are above 4 GiB
    f.init();
    CHECK(!f.ok);
    CHECK(f.err == xhci::init_error::no_memory);
  }
}

TEST_CASE("xhci: scratchpad buffers are given when the controller asks, and refused past limits") {
  sim_xhci::options o;
  o.scratchpads = 4;
  {
    fixture f(o);
    REQUIRE(f.ok); // the model fails the start (HCE) without them
    CHECK_EQ(f.drv.scratchpads(), 4u);
    CHECK(f.dev.running());
  }
  o.scratchpads = 9; // limits<> holds 8
  fixture g(o);
  CHECK(!g.ok);
  CHECK(g.err == xhci::init_error::no_memory);
}

TEST_CASE("xhci: the firmware hands the controller over through legacy support") {
  sim_xhci::options o;
  o.legacy = true;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK(f.dev.os_owned());
  CHECK(f.dev.smi_off());
  CHECK_EQ(f.drv.stats().handoff_timeouts, 0u);
  fixture g(o, false);
  g.dev.bios_keeps = true;
  g.init();
  REQUIRE(g.ok); // taken anyway after the limit, as Linux does
  CHECK_EQ(g.drv.stats().handoff_timeouts, 1u);
}

// --- ports and enumeration ---------------------------------------------------------------------

TEST_CASE("xhci: a USB 3 device enumerates with a 512-byte control endpoint") {
  fixture f;
  REQUIRE(f.ok);
  ecm_model fn(ecm_at(usb::speed::super));
  make_speed(fn, usb::speed::super);
  f.dev.attach(usb3_port, &fn);
  auto p = f.drv.port(usb3_port);
  CHECK(p.connected);
  CHECK(p.enabled); // a USB 3 link enables itself
  CHECK(p.speed == usb::speed::super);
  usb::device d;
  REQUIRE(enumerate_on(f, usb3_port, 1, d).has_value());
  CHECK(d.speed == usb::speed::super);
  CHECK_EQ(d.ep0.max_packet, 512u);
  CHECK_EQ(d.descriptor.vendor, 0x0525);
  // Address Device BSR=1 for the first request, then BSR=0 for SET_ADDRESS.
  REQUIRE(f.dev.address_commands.size() == 2u);
  CHECK(f.dev.address_commands[0].second);
  CHECK(!f.dev.address_commands[1].second);
  const std::uint8_t id = f.drv.slot_of(1);
  CHECK(id != 0);
  CHECK_EQ(fn.address, id); // the controller's SET_ADDRESS gave the slot ID
  CHECK_EQ(f.dev.slot(id).state, xhci::slot_ctx::addressed);
}

TEST_CASE("xhci: a USB 2 port is enabled by its reset, at the device's speed") {
  for (usb::speed s : {usb::speed::high, usb::speed::full, usb::speed::low}) {
    fixture f;
    REQUIRE(f.ok);
    ecm_model fn(ecm_at(s));
    make_speed(fn, s);
    f.dev.attach(usb2_port, &fn);
    CHECK(f.drv.port(usb2_port).connected);
    CHECK(!f.drv.port(usb2_port).enabled);
    usb::device d;
    REQUIRE(enumerate_on(f, usb2_port, 3, d).has_value());
    CHECK(f.drv.port(usb2_port).enabled);
    CHECK(d.speed == s);
    CHECK(f.drv.port(usb2_port).speed == s);
    CHECK_EQ(d.ep0.max_packet, fn.max_packet0);
  }
}

TEST_CASE("xhci: port speeds come from the protocol capability's PSIs when it has them") {
  sim_xhci::options o;
  o.custom_psi = true; // full 5, low 6, high 7
  for (usb::speed s : {usb::speed::high, usb::speed::low}) {
    fixture f(o);
    REQUIRE(f.ok);
    ecm_model fn(ecm_at(s));
    make_speed(fn, s);
    f.dev.attach(usb2_port, &fn);
    usb::device d;
    REQUIRE(enumerate_on(f, usb2_port, 1, d).has_value());
    CHECK(d.speed == s);
  }
}

TEST_CASE("xhci: 64-byte contexts when the controller uses them") {
  sim_xhci::options o;
  o.csz = true;
  ecm_fixture f(usb::speed::super, o);
  REQUIRE(f.up);
  CHECK_EQ(f.drv.context_bytes(), 64u);
  REQUIRE(f.send(1000, 3));
  f.settle();
  REQUIRE(f.fn.from_host.size() == 1u);
}

// --- ECM over the controller -------------------------------------------------------------------

TEST_CASE("xhci: ECM comes up and passes the packet contract at super, high and full speed") {
  for (usb::speed s : {usb::speed::super, usb::speed::high, usb::speed::full}) {
    for (const char* name : io::testing::packet_case_names) {
      ecm_fixture f(s);
      REQUIRE(f.up);
      const auto r = io::testing::run_packet_case(f, name);
      if (!r.ok())
        std::fprintf(stderr, "  speed %d %s: %s\n", static_cast<int>(s), r.suite_case, r.expr);
      CHECK(r.ok());
    }
  }
}

TEST_CASE("xhci: frames of every size around packet boundaries, both ways") {
  for (usb::speed s : {usb::speed::super, usb::speed::full}) {
    ecm_fixture f(s);
    REQUIRE(f.up);
    const std::size_t sizes[] = {14, 63, 64, 65, 511, 512, 513, 1023, 1024, 1025, 1514};
    for (std::size_t n : sizes)
      f.fn.to_host.push_back(f.frame(n, static_cast<std::uint8_t>(n)));
    for (std::size_t n : sizes) {
      auto r = f.receive_now();
      REQUIRE(r.status.has_value());
      CHECK_EQ(*r.status, n);
      CHECK_EQ(std::to_integer<std::size_t>(r.buffer.bytes()[0]), n & 0xff);
      REQUIRE(f.send(n, 1));
      f.settle(time::milliseconds(5));
    }
    f.settle();
    REQUIRE(f.fn.from_host.size() == std::size(sizes));
    for (std::size_t i = 0; i < std::size(sizes); ++i)
      CHECK_EQ(f.fn.from_host[i].size(), sizes[i]);
    CHECK(f.drv.stats().short_packets > 0);
  }
}

TEST_CASE("xhci: transfer rings wrap through their link TRBs") {
  ecm_fixture f(usb::speed::high);
  REQUIRE(f.up);
  // Each frame is one TD on the OUT ring (one TRB): well past 63 TRBs.
  for (int i = 0; i < 150; ++i) {
    REQUIRE(f.send(100 + static_cast<std::size_t>(i), static_cast<std::uint8_t>(i)));
    f.settle(time::milliseconds(2));
  }
  f.settle();
  REQUIRE(f.fn.from_host.size() == 150u);
  for (int i = 0; i < 150; ++i)
    CHECK_EQ(f.fn.from_host[static_cast<std::size_t>(i)].size(),
             100u + static_cast<std::size_t>(i));
}

// A bulk pipe straight on the ECM model's data endpoints (alternate 1 of interface 1).
struct bulk_fixture : fixture {
  explicit bulk_fixture(usb::speed s = usb::speed::high) : fn(ecm_at(s)) {
    make_speed(fn, s);
    port = s == usb::speed::super ? usb3_port : usb2_port;
    dev.attach(port, &fn);
    REQUIRE(ok);
    REQUIRE(enumerate_on(*this, port, 1, d).has_value());
    configure(2);
    alternate(1);
    in = usb::pipe{
        1,     2,    usb::direction::in, usb::transfer_type::bulk, fn.o_.bulk_packet, 0, d.speed,
        false, false};
    out = in;
    out.dir = usb::direction::out;
  }
  void configure(std::uint8_t v) {
    auto r = request(*this, d.ep0, usb::set_configuration(v), pool.try_acquire());
    REQUIRE(r.status.has_value());
  }
  void alternate(std::uint8_t alt) {
    auto r = request(*this, d.ep0, usb::set_interface(1, alt), pool.try_acquire());
    REQUIRE(r.status.has_value());
  }
  io::completion<std::size_t> transfer(usb::pipe& p, lease l, io::cancel_token t = {}) {
    io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
    REQUIRE(run(transfer_task(drv, p, std::move(l), t, o)));
    return o;
  }
  ecm_model fn;
  unsigned port = 0;
  usb::device d;
  usb::pipe in{}, out{};
};

// `n` bytes of `store` starting `before` bytes ahead of a 64 KiB line.
inline std::span<std::byte> across_line(std::vector<std::byte>& store, std::size_t n,
                                        std::size_t before) {
  store.assign(n + 2 * 0x10000, std::byte{0});
  const auto base = reinterpret_cast<std::uintptr_t>(store.data());
  const std::size_t line = 0x10000 - (base & 0xffff);
  return std::span(store).subspan(line + 0x10000 - before, n);
}
inline lease filled(std::span<std::byte> s) {
  for (std::size_t i = 0; i < s.size(); ++i)
    s[i] = static_cast<std::byte>(i * 7 + 1);
  lease l = lease::borrow(s);
  l.commit(static_cast<std::uint32_t>(s.size()));
  return l;
}

TEST_CASE("xhci: a transfer across 64 KiB lines is split into TRBs that never cross one") {
  bulk_fixture f;
  std::vector<std::byte> store;
  // 100 000 bytes starting 1000 bytes before a line: three TRBs; the model flags a TRB
  // across a line.
  const auto span = across_line(store, 100'000, 1000);
  auto r = f.transfer(f.out, filled(span));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 100'000u);
  // The model takes a frame per short packet: 100 000 is not a multiple of 512.
  REQUIRE(f.fn.from_host.size() == 1u);
  CHECK_EQ(f.fn.from_host[0].size(), 100'000u);
  CHECK(std::memcmp(f.fn.from_host[0].data(), span.data(), 100'000) == 0);
}

TEST_CASE("xhci: TDs of several TRBs chain through the link TRB when the ring wraps") {
  bulk_fixture f;
  std::vector<std::byte> store;
  // Two TRBs each on a ring of 63: the 32nd TD has the link TRB between its two TRBs.
  const auto span = across_line(store, 70'000, 10'000);
  for (int i = 0; i < 40; ++i) {
    auto r = f.transfer(f.out, filled(span));
    REQUIRE(r.status.has_value());
    CHECK_EQ(*r.status, 70'000u);
  }
  REQUIRE(f.fn.from_host.size() == 40u);
  for (const auto& x : f.fn.from_host)
    CHECK_EQ(x.size(), 70'000u);
}

TEST_CASE("xhci: a short IN ends the TD with the bytes it carried") {
  bulk_fixture f;
  f.fn.to_host.push_back(usb::testing::bytes(700, std::byte{0x5a}));
  lease l = f.pool.try_acquire();
  auto r = f.transfer(f.in, std::move(l));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 700u);
  CHECK_EQ(r.buffer.size(), 700u);
  CHECK(f.drv.stats().short_packets >= 1);
}

TEST_CASE("xhci: an IN spanning several TRBs reports the bytes before the short one") {
  bulk_fixture f;
  std::vector<std::byte> store;
  // A buffer 512 bytes before a 64 KiB line: the TD's first TRB holds one packet, and the
  // short packet lands in the second.
  lease l = lease::borrow(across_line(store, 4096, 512));
  usb::testing::bytes frame(1500);
  for (std::size_t i = 0; i < frame.size(); ++i)
    frame[i] = static_cast<std::byte>(i);
  f.fn.to_host.push_back(frame);
  auto r = f.transfer(f.in, std::move(l));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 1500u);
  REQUIRE(r.buffer.size() == 1500u);
  CHECK(std::memcmp(r.buffer.bytes().data(), frame.data(), 1500) == 0);
}

TEST_CASE("xhci: a zero-length OUT is one TRB that moves no data") {
  bulk_fixture f;
  auto r = f.transfer(f.out, f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 0u);
  CHECK_EQ(f.fn.zero_length_out, 1u);
}

// --- reconfiguration and toggles ---------------------------------------------------------------

lease bytes_lease(fixture& f, std::size_t n, std::uint8_t k) {
  lease l = f.pool.try_acquire();
  auto s = l.append(static_cast<std::uint32_t>(n));
  for (std::size_t i = 0; i < n; ++i)
    s[i] = static_cast<std::byte>(k + i);
  return l;
}

TEST_CASE("xhci: SET_INTERFACE, SET_CONFIGURATION and a cleared halt reconfigure the endpoints") {
  bulk_fixture f;
  // One packet each way: both toggles at DATA1.
  REQUIRE(f.transfer(f.out, bytes_lease(f, 100, 1)).status.has_value());
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{1}));
  REQUIRE(f.transfer(f.in, f.pool.try_acquire()).status.has_value());
  const auto before = f.drv.stats().reconfigurations;
  // The device's toggles go back to DATA0: the controller's must too (the fixture checks
  // the model saw no packet out of step).
  f.alternate(1);
  REQUIRE(f.transfer(f.out, bytes_lease(f, 100, 2)).status.has_value());
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{2}));
  REQUIRE(f.transfer(f.in, f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.drv.stats().reconfigurations, before + 2);
  // CLEAR_FEATURE(ENDPOINT_HALT) of bulk OUT 2 only.
  auto r = request(f, f.d.ep0, usb::clear_halt(0x02), f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  REQUIRE(f.transfer(f.out, bytes_lease(f, 100, 3)).status.has_value());
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{3}));
  REQUIRE(f.transfer(f.in, f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.drv.stats().reconfigurations, before + 3);
  // SET_CONFIGURATION: both again, after the old ones were dropped. The IN endpoint is
  // dropped from the controller at once (its bandwidth freed), not when next used.
  const unsigned id = f.drv.slot_of(f.d.address);
  const unsigned in_dci = 2 * 2 + 1; // endpoint 2 IN
  CHECK(f.dev.endpoint_enabled(id, in_dci));
  f.configure(2);
  CHECK(!f.dev.endpoint_enabled(id, in_dci));
  f.alternate(1);
  REQUIRE(f.transfer(f.out, bytes_lease(f, 100, 4)).status.has_value());
  CHECK_EQ(f.fn.from_host.size(), 4u);
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

TEST_CASE("xhci: SET_CONFIGURATION under a waiting read configures its endpoint again") {
  bulk_fixture f;
  // The notification endpoint, interrupt IN 1: it exists in every alternate setting.
  usb::pipe notify{1,     1,    usb::direction::in, usb::transfer_type::interrupt, 16, 5, f.d.speed,
                   false, false};
  f.fn.notifications.clear();
  f.fn.notify_connection(true);
  REQUIRE(f.transfer(notify, f.pool.try_acquire()).status.has_value()); // toggles at DATA1
  io::cancel_source src;
  io::completion<std::size_t> waiting{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, notify, f.pool.try_acquire(), src.token(), waiting), &hook);
  f.spin(10); // the TD is on the ring; the device NAKs
  REQUIRE(!hook.done);
  // The endpoint is busy, so it is not dropped with the idle ones.
  f.configure(2);
  CHECK(f.dev.endpoint_enabled(f.drv.slot_of(f.d.address), 2 * 1 + 1)); // endpoint 1 IN
  src.request_cancel();
  f.spin(20);
  REQUIRE(hook.done);
  CHECK(!waiting.status && waiting.status.error() == io::error::canceled);
  // The device is at DATA0: the next read starts from there too.
  const auto before = f.drv.stats().reconfigurations;
  f.fn.notify_connection(false);
  f.fn.notify_connection(true); // one to spare, so that a lost packet fails a check, not a wait
  REQUIRE(f.transfer(notify, f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.drv.stats().reconfigurations, before + 1);
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

TEST_CASE("xhci: a pipe whose packet size changes is configured again") {
  bulk_fixture f;
  REQUIRE(f.transfer(f.out, bytes_lease(f, 600, 1)).status.has_value());
  usb::pipe smaller = f.out;
  smaller.max_packet = 64;
  const auto before = f.drv.stats().reconfigurations;
  f.alternate(1);
  REQUIRE(f.transfer(smaller, bytes_lease(f, 100, 2)).status.has_value());
  CHECK_EQ(f.drv.stats().reconfigurations, before + 1);
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

TEST_CASE("xhci: a full-speed device's EP0 packet size learned after addressing is evaluated") {
  fixture f;
  REQUIRE(f.ok);
  ecm_model fn(ecm_at(usb::speed::full));
  make_speed(fn, usb::speed::full);
  f.dev.attach(usb2_port, &fn);
  usb::device d;
  REQUIRE(enumerate_on(f, usb2_port, 1, d).has_value());
  // The core addressed it with 64; a request with 8 changes the context.
  usb::pipe p = d.ep0;
  p.max_packet = 8;
  lease l = f.pool.try_acquire();
  auto r = request(f, p, usb::get_descriptor(usb::descriptor::device, 0, 18), std::move(l));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 18u);
  CHECK_EQ(f.drv.stats().evaluations, 1u);
}

// --- hubs --------------------------------------------------------------------------------------

using hub_dev = usb::hub_device<driver, exec::executor>;

struct hub_fixture : fixture {
  explicit hub_fixture(usb::speed hub_speed = usb::speed::full,
                       usb::speed fn_speed = usb::speed::full)
      : fn(ecm_at(fn_speed)), hub(f_ports), hd(drv, ex) {
    make_speed(hub, hub_speed);
    make_speed(fn, fn_speed);
    dev.attach(usb2_port, &hub);
    dev.plug(hub, 2, &fn);
    REQUIRE(ok);
    REQUIRE(enumerate_on(*this, usb2_port, 1, hub_d).has_value());
    io::result<void> r = std::unexpected(io::error::closed);
    REQUIRE(run(start_hub(*this, r)));
    REQUIRE(r.has_value());
  }
  static constexpr std::uint8_t f_ports = 4;
  static task<void> start_hub(hub_fixture& f, io::result<void>& out) {
    out = co_await f.hd.start(f.hub_d, f.pool.try_acquire(), {});
  }
  static task<void> port_task(hub_fixture& f, std::uint8_t port, std::uint8_t address,
                              usb::device& d, io::result<void>& out) {
    lease scratch = f.pool.try_acquire();
    out = co_await f.hd.enumerate_port(port, address, scratch, d, {});
  }
  io::result<void> enumerate_port(std::uint8_t port, std::uint8_t address, usb::device& d) {
    io::result<void> r = std::unexpected(io::error::closed);
    if (!run(port_task(*this, port, address, d, r)))
      return std::unexpected(io::error::timed_out);
    return r;
  }
  ecm_model fn;
  hub_model hub;
  hub_dev hd;
  usb::device hub_d, fn_d;
};

TEST_CASE("xhci: a device behind a hub gets a route string, and the hub its hub fields") {
  hub_fixture f;
  const std::uint8_t hub_slot = f.drv.slot_of(1);
  REQUIRE(hub_slot != 0);
  CHECK(f.dev.slot(hub_slot).hub);
  CHECK_EQ(f.dev.slot(hub_slot).ports, 4u);
  CHECK_EQ(f.drv.stats().hub_updates, 1u);
  REQUIRE(f.enumerate_port(2, 3, f.fn_d).has_value());
  const std::uint8_t id = f.drv.slot_of(3);
  REQUIRE(id != 0);
  CHECK_EQ(f.dev.slot(id).route, 0x2u);
  CHECK_EQ(f.dev.slot(id).root_port, usb2_port);
  CHECK_EQ(f.dev.slot(id).tt_slot, 0u); // a full-speed hub has no TT
  // ECM behind the hub.
  ecm e(f.drv, f.ex);
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(start_ecm(f, f.fn_d, e, r)));
  REQUIRE(r.has_value());
  lease l = f.pool.try_acquire();
  std::memset(l.append(60).data(), 0x33, 60);
  REQUIRE(e.try_transmit(std::move(l)).has_value());
  f.settle();
  CHECK_EQ(f.fn.from_host.size(), 1u);
}

TEST_CASE("xhci: a full-speed device behind a high-speed hub names the hub's TT") {
  hub_fixture f(usb::speed::high, usb::speed::full);
  REQUIRE(f.enumerate_port(2, 3, f.fn_d).has_value());
  const std::uint8_t id = f.drv.slot_of(3);
  REQUIRE(id != 0);
  CHECK_EQ(f.dev.slot(id).tt_slot, f.drv.slot_of(1));
  CHECK_EQ(f.dev.slot(id).tt_port, 2u);
  // And a high-speed device behind it does not.
  hub_fixture g(usb::speed::high, usb::speed::high);
  REQUIRE(g.enumerate_port(2, 3, g.fn_d).has_value());
  CHECK_EQ(g.dev.slot(g.drv.slot_of(3)).tt_slot, 0u);
}

struct two_hubs {
  hub_dev &top, &inner;
  usb::device &top_d, &inner_d, &fn_d;
};
task<void> two_deep(fixture& f, two_hubs& h, io::result<void>& out) {
  out = co_await h.top.start(h.top_d, f.pool.try_acquire(), {});
  if (!out)
    co_return;
  lease scratch = f.pool.try_acquire();
  out = co_await h.top.enumerate_port(3, 2, scratch, h.inner_d, {});
  if (!out)
    co_return;
  out = co_await h.inner.start(h.inner_d, f.pool.try_acquire(), {});
  if (!out)
    co_return;
  out = co_await h.inner.enumerate_port(1, 3, scratch, h.fn_d, {});
}
task<void> disable_hub_port(hub_fixture& f, std::uint8_t port, io::result<void>& out) {
  out = co_await f.hd.disable_port(port, {});
}

TEST_CASE("xhci: hubs two deep build the route string tier by tier") {
  fixture f;
  REQUIRE(f.ok);
  hub_model top(4), inner(4);
  ecm_model fn(ecm_at(usb::speed::full));
  f.dev.attach(usb2_port, &top);
  f.dev.plug(top, 3, &inner);
  f.dev.plug(inner, 1, &fn);
  usb::device top_d, inner_d, fn_d;
  REQUIRE(enumerate_on(f, usb2_port, 1, top_d).has_value());
  hub_dev a(f.drv, f.ex), b(f.drv, f.ex);
  io::result<void> r = std::unexpected(io::error::closed);
  two_hubs h{a, b, top_d, inner_d, fn_d};
  REQUIRE(f.run(two_deep(f, h, r)));
  REQUIRE(r.has_value());
  CHECK_EQ(f.dev.slot(f.drv.slot_of(3)).route, 0x13u);
  CHECK(f.dev.slot(f.drv.slot_of(2)).hub);
}

TEST_CASE("xhci: a hub port's reset or disable takes the device behind it away") {
  hub_fixture f;
  REQUIRE(f.enumerate_port(2, 3, f.fn_d).has_value());
  const std::uint8_t id = f.drv.slot_of(3);
  REQUIRE(id != 0);
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(disable_hub_port(f, 2, r)));
  REQUIRE(r.has_value());
  f.spin();
  CHECK_EQ(f.drv.slot_of(3), 0u);
  CHECK(!f.dev.slot(id).enabled); // Disable Slot
  // A transfer to the old address fails at once.
  lease l = f.pool.try_acquire();
  auto c =
      request(f, f.fn_d.ep0, usb::get_descriptor(usb::descriptor::device, 0, 18), std::move(l));
  CHECK(!c.status && c.status.error() == io::error::not_connected);
  // Enumerated again on the same port.
  REQUIRE(f.enumerate_port(2, 4, f.fn_d).has_value());
  CHECK(f.drv.slot_of(4) != 0);
}

// --- HID keyboard ------------------------------------------------------------------------------

class keyboard_model : public usb::testing::standard_function {
public:
  keyboard_model() {
    using usb::testing::put;
    put(device_descriptor, {18, usb::descriptor::device, 0x00, 0x02, 0, 0, 0, 8, 0x27, 0x06, 0x01,
                            0x00, 0, 1, 0, 0, 0, 1});
    max_packet0 = 8;
    speed = usb::speed::low;
    usb::testing::bytes c;
    put(c, {9, usb::descriptor::configuration, 0, 0, 1, 1, 0, 0xa0, 50});
    put(c, {9, usb::descriptor::interface, 0, 0, 1, usb::hid::class_hid, usb::hid::subclass_boot,
            usb::hid::protocol_keyboard, 0});
    put(c, {9, 0x21, 0x11, 0x01, 0, 1, 0x22, 63, 0});
    put(c, {7, usb::descriptor::endpoint, 0x81, 3, 8, 0, 10});
    c[2] = static_cast<std::byte>(c.size());
    configurations = {c};
  }
  std::deque<usb::testing::bytes> reports;
  usb::testing::reply in(std::uint8_t ep, std::size_t max, usb::testing::bytes& data) override {
    data.clear();
    if (configuration != 1 || ep != 1)
      return usb::testing::reply::stall;
    if (reports.empty())
      return usb::testing::reply::nak;
    data = reports.front();
    if (data.size() > max)
      data.resize(max);
    reports.pop_front();
    return usb::testing::reply::ack;
  }
  usb::testing::reply out(std::uint8_t, std::span<const std::byte>) override {
    return usb::testing::reply::stall;
  }
  void press(std::uint8_t key) {
    usb::testing::bytes r(8, std::byte{0});
    r[2] = std::byte{key};
    reports.push_back(r);
    reports.emplace_back(8, std::byte{0});
  }

protected:
  usb::testing::reply class_request(const usb::setup_packet&, std::span<const std::byte>,
                                    usb::testing::bytes&) override {
    return usb::testing::reply::ack;
  }
};

using keyboard_t = usb::hid::keyboard<driver, exec::executor>;
task<void> start_keyboard(fixture& f, usb::device& d, keyboard_t& k, io::result<void>& out) {
  lease buf = f.pool.try_acquire();
  auto c = co_await usb::read_configuration(f.drv, f.ex, d, 0, buf, {});
  if (!c) {
    out = std::unexpected(c.error());
    co_return;
  }
  const auto kf = usb::hid::find_keyboard(buf.bytes());
  if (!kf) {
    out = std::unexpected(io::error::unsupported);
    co_return;
  }
  out = co_await k.start(d, *kf, std::move(buf), {});
}

TEST_CASE("xhci: a low-speed boot keyboard types through the interrupt endpoint") {
  fixture f;
  REQUIRE(f.ok);
  keyboard_model kb;
  f.dev.attach(usb2_port, &kb);
  usb::device d;
  REQUIRE(enumerate_on(f, usb2_port, 1, d).has_value());
  CHECK(d.speed == usb::speed::low);
  keyboard_t k(f.drv, f.ex);
  io::cancel_source stop;
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(start_keyboard(f, d, k, r)));
  REQUIRE(r.has_value());
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(k.run(stop.token()), &hook);
  kb.press(0x04); // 'a'
  kb.press(0x05); // 'b'
  f.settle(time::milliseconds(200));
  std::string typed;
  while (auto e = k.next())
    if (e->pressed && e->ascii != 0)
      typed.push_back(e->ascii);
  CHECK_EQ(typed, std::string("ab"));
  // Stopping the reader cancels its pending read (Stop Endpoint).
  stop.request_cancel();
  f.settle(time::milliseconds(20));
  CHECK(hook.done);
  CHECK(f.drv.stats().cancels >= 1);
}

// --- re-enumeration ----------------------------------------------------------------------------

TEST_CASE("xhci: a device unplugged and plugged again is enumerated again on a new slot") {
  ecm_fixture f(usb::speed::super);
  REQUIRE(f.up);
  const std::uint8_t first = f.drv.slot_of(1);
  f.dev.detach(usb3_port);
  f.spin();
  CHECK(!f.dev.slot(first).enabled);
  CHECK_EQ(f.drv.slot_of(1), 0u);
  CHECK(f.drv.stats().port_losses >= 1);
  f.dev.attach(usb3_port, &f.fn);
  usb::device d;
  REQUIRE(enumerate_on(f, usb3_port, 1, d).has_value());
  CHECK(f.drv.slot_of(1) != 0);
}

using root_path_t = usb::cdc::root_path<root, exec::executor>;
task<void> attach_path(ecm_fixture& f, root_path_t& p, io::result<usb::cdc::ecm_function>& out) {
  lease scratch = f.pool.try_acquire();
  out = co_await p.attach(scratch, {});
}

TEST_CASE("xhci: a root path re-enumerates the function over a root port view") {
  ecm_fixture f(usb::speed::high);
  REQUIRE(f.up);
  auto view = f.drv.root_port(usb2_port);
  root_path_t path(view, f.ex);
  f.dev.detach(usb2_port);
  f.spin();
  CHECK(f.drv.stats().port_losses >= 1);
  f.dev.attach(usb2_port, &f.fn);
  io::result<usb::cdc::ecm_function> fn = std::unexpected(io::error::closed);
  REQUIRE(f.run(attach_path(f, path, fn)));
  REQUIRE(fn.has_value());
}

} // namespace
