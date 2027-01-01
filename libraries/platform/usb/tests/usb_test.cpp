// USB core and CDC-ECM against the simulated host and functions (testing/sim_host.hpp):
// the descriptor parsers on good and hostile input; the transfer queue (per-pipe order,
// channels exhausted, cancellation waiting and running); root-port reset and enumeration
// with each way a device can fail; find_ecm; the ECM driver's bring-up, the shared packet
// contract, framing (zero-length packets both ways, runts, over-long frames), back
// pressure and link notifications.
//
// Sections: descriptors; transfers; enumeration; ECM; hubs; review fixes. The transmit
// deadline and recovery after a loss are in recovery_test.cpp, the shared bench in
// sim_bench.hpp. `tools/check.py list "usb: <words>"` finds a case.
#include "sim_bench.hpp"

#include <cstdlib>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/testing/panics.hpp>

using namespace usb_tests;

namespace {

using pipe = vtr::usb::pipe; // not POSIX pipe(), which <unistd.h> may declare

std::span<const std::byte> view(const testing_bytes& b) { return {b.data(), b.size()}; }
testing_bytes make(std::initializer_list<unsigned> v) {
  testing_bytes b;
  usb::testing::put(b, v);
  return b;
}

// --- descriptors ----------------------------------------------------------------------------

TEST_CASE("usb: setup packets encode little-endian and decode back") {
  const auto s = get_descriptor(descriptor::string, 4, 0x1234, lang_en_us);
  std::array<std::byte, 8> b{};
  s.encode(b);
  CHECK_EQ(std::to_integer<int>(b[0]), 0x80);
  CHECK_EQ(std::to_integer<int>(b[1]), 6);
  CHECK_EQ(std::to_integer<int>(b[2]), 4);
  CHECK_EQ(std::to_integer<int>(b[3]), 3);
  CHECK_EQ(std::to_integer<int>(b[4]), 0x09);
  CHECK_EQ(std::to_integer<int>(b[5]), 0x04);
  CHECK_EQ(std::to_integer<int>(b[6]), 0x34);
  CHECK_EQ(std::to_integer<int>(b[7]), 0x12);
  CHECK(setup_packet::decode(b) == s);
  CHECK(s.in());
  CHECK(!set_address(5).in());
}

TEST_CASE("usb: device descriptor parses and refuses bad packet sizes and lengths") {
  ecm_model m;
  const auto d = parse_device_descriptor(view(m.device_descriptor));
  REQUIRE(d.has_value());
  CHECK_EQ(d->max_packet0, 64);
  CHECK_EQ(d->vendor, 0x0525);
  CHECK_EQ(d->configurations, 2);
  CHECK(!parse_device_descriptor(view(m.device_descriptor).first(17)));
  auto bad = m.device_descriptor;
  bad[7] = std::byte{12}; // not 8, 16, 32 or 64
  CHECK(!parse_max_packet0(view(bad)));
  CHECK(!parse_device_descriptor(view(bad)));
  bad = m.device_descriptor;
  bad[1] = std::byte{2}; // not a device descriptor
  CHECK(!parse_max_packet0(view(bad)));
  bad = m.device_descriptor;
  bad[0] = std::byte{17}; // bLength short of 18
  CHECK(!parse_max_packet0(view(bad)));
  bad = m.device_descriptor;
  bad[17] = std::byte{0}; // no configuration
  CHECK(!parse_device_descriptor(view(bad)));
  CHECK_EQ(*parse_max_packet0(view(m.device_descriptor).first(8)), 64);
}

TEST_CASE("usb: a USB 3 device's 09h is a 512-byte control endpoint, only with bcdUSB 3") {
  ecm_model m;
  auto ss = m.device_descriptor;
  ss[2] = std::byte{0x00};
  ss[3] = std::byte{0x03}; // bcdUSB 3.0
  ss[7] = std::byte{9};    // 2^9
  CHECK_EQ(*parse_max_packet0(view(ss)), 512);
  const auto d = parse_device_descriptor(view(ss));
  REQUIRE(d.has_value());
  CHECK_EQ(d->max_packet0, 512);
  ss[3] = std::byte{0x02}; // bcdUSB 2.0: 9 is no packet size
  CHECK(!parse_max_packet0(view(ss)));
}

TEST_CASE("usb: configuration header refuses a total length below the header") {
  ecm_model m;
  const auto h = parse_configuration_header(view(m.configurations[1]));
  REQUIRE(h.has_value());
  CHECK_EQ(h->value, 2);
  CHECK_EQ(h->total_length, m.configurations[1].size());
  auto bad = m.configurations[1];
  bad[2] = std::byte{8};
  bad[3] = std::byte{0};
  CHECK(!parse_configuration_header(view(bad)));
  CHECK(!parse_configuration_header(view(bad).first(8)));
}

TEST_CASE("usb: descriptor walker stops at a short or overrunning descriptor") {
  ecm_model m;
  descriptor_walker ok(view(m.configurations[1]));
  int n = 0;
  while (ok.next())
    ++n;
  CHECK(!ok.malformed());
  CHECK_EQ(n, 10);
  for (unsigned len : {0u, 1u, 200u}) {
    auto bad = m.configurations[1];
    bad[9] = std::byte(len); // the first interface descriptor's bLength
    descriptor_walker w(view(bad));
    int k = 0;
    while (w.next())
      ++k;
    CHECK(w.malformed());
    CHECK_EQ(k, 1);
  }
  auto odd = make({9, 2, 10, 0, 1, 1, 0, 0, 0, 5}); // one stray byte after the header
  descriptor_walker w(view(odd));
  CHECK(w.next().has_value());
  CHECK(!w.next());
  CHECK(w.malformed());
}

TEST_CASE("usb: endpoint parser refuses endpoint 0, size 0, reserved bits and isochronous") {
  auto ep = [](std::initializer_list<unsigned> v) {
    static testing_bytes b;
    b = make(v);
    return descriptor_view{descriptor::endpoint, view(b)};
  };
  const auto good = parse_endpoint(ep({7, 5, 0x82, 2, 0x00, 0x02, 0}));
  REQUIRE(good.has_value());
  CHECK_EQ(good->number(), 2);
  CHECK(good->dir() == direction::in);
  CHECK_EQ(good->max_packet, 512);
  CHECK(!parse_endpoint(ep({7, 5, 0x80, 2, 64, 0, 0}))); // endpoint 0
  CHECK(!parse_endpoint(ep({7, 5, 0x81, 2, 0, 0, 0})));  // size 0
  CHECK(!parse_endpoint(ep({7, 5, 0x91, 2, 64, 0, 0}))); // reserved address bits
  CHECK(!parse_endpoint(ep({7, 5, 0x81, 1, 64, 0, 1}))); // isochronous
  CHECK(!parse_endpoint(ep({6, 5, 0x81, 2, 64, 0})));    // short
  CHECK_EQ(parse_endpoint(ep({7, 5, 0x81, 3, 0x40, 0x18, 4}))->max_packet, 64); // mult bits off
}

TEST_CASE("usb: MAC string parses hex digits only, twelve of them, unicast") {
  using sf = usb::testing::standard_function;
  const auto m = parse_mac_string(view(sf::string_descriptor("0276747200aB")));
  REQUIRE(m.has_value());
  CHECK(*m == (io::mac_address{{0x02, 0x76, 0x74, 0x72, 0x00, 0xab}}));
  CHECK(!parse_mac_string(view(sf::string_descriptor("0276747200a"))));   // eleven
  CHECK(!parse_mac_string(view(sf::string_descriptor("0276747200abc")))); // thirteen
  CHECK(!parse_mac_string(view(sf::string_descriptor("02767472g0ab"))));  // not hex
  CHECK(!parse_mac_string(view(sf::string_descriptor("037674720001"))));  // multicast
  CHECK(!parse_mac_string(view(sf::string_descriptor("000000000000"))));  // zero
  auto wide = sf::string_descriptor("027674720002");
  wide[3] = std::byte{0x01}; // U+0130, not an ASCII digit
  CHECK(!parse_mac_string(view(wide)));
  auto longer = sf::string_descriptor("027674720002");
  longer[0] = std::byte{40}; // bLength past the bytes received
  CHECK(!parse_mac_string(view(longer)));
  CHECK(!parse_first_language(view(make({2, 3}))));
  CHECK_EQ(*parse_first_language(view(make({4, 3, 0x09, 0x04}))), 0x0409);
}

TEST_CASE("usb: find_ecm finds the function and its endpoints") {
  ecm_model m;
  CHECK(!cdc::find_ecm(view(m.configurations[0])));
  const auto f = cdc::find_ecm(view(m.configurations[1]));
  REQUIRE(f.has_value());
  CHECK_EQ(f->configuration, 2);
  CHECK_EQ(f->control_interface, 0);
  CHECK_EQ(f->data_interface, 1);
  CHECK_EQ(f->data_alternate, 1);
  CHECK_EQ(f->mac_string, 4);
  CHECK_EQ(f->max_segment, 1514);
  CHECK_EQ(f->bulk_in.address, 0x82);
  CHECK_EQ(f->bulk_out.address, 0x02);
  REQUIRE(f->notify.has_value());
  CHECK_EQ(f->notify->address, 0x81);
}

TEST_CASE("usb: find_ecm refuses a function missing its union, Ethernet or bulk endpoints") {
  ecm_model m;
  const auto& c = m.configurations[1];
  auto without = [&](std::size_t at, std::size_t len) {
    testing_bytes b(c.begin(), c.begin() + static_cast<std::ptrdiff_t>(at));
    b.insert(b.end(), c.begin() + static_cast<std::ptrdiff_t>(at + len), c.end());
    b[2] = static_cast<std::byte>(b.size());
    b[3] = std::byte{0};
    return b;
  };
  // Offsets in the ECM configuration: header 0, interface 9, header fd 18, union 23,
  // Ethernet 28, interrupt endpoint 41, data alt 0 48, data alt 1 57, bulk IN 66, OUT 73.
  CHECK(!cdc::find_ecm(view(without(23, 5))));  // no union
  CHECK(!cdc::find_ecm(view(without(28, 13)))); // no Ethernet descriptor
  CHECK(!cdc::find_ecm(view(without(73, 7))));  // no bulk OUT
  CHECK(!cdc::find_ecm(view(without(66, 7))));  // no bulk IN
  CHECK(cdc::find_ecm(view(without(41, 7))));   // no notification endpoint: fine
  CHECK(!cdc::find_ecm(view(without(41, 7)))->notify);
  auto b = c;
  b[26] = std::byte{3}; // the union's master is not the communications interface
  CHECK(!cdc::find_ecm(view(b)));
  b = c;
  b[36] = std::byte{63};
  b[37] = std::byte{0}; // wMaxSegmentSize 63: below 64
  CHECK(!cdc::find_ecm(view(b)));
  b = c;
  b[36] = std::byte{0xea};
  b[37] = std::byte{0x05}; // 1514 + 0x100: taken as 1514
  CHECK_EQ(cdc::find_ecm(view(b))->max_segment, 1514);
  b = c;
  b[31] = std::byte{0}; // no MAC string
  CHECK(!cdc::find_ecm(view(b)));
  b = c;
  b[2] = std::byte{static_cast<unsigned char>(c.size() + 1)}; // total past the bytes
  CHECK(!cdc::find_ecm(view(b)));
}

TEST_CASE("usb: notifications parse and refuse bad headers") {
  const auto n = cdc::parse_notification(view(make({0xa1, 0, 1, 0, 0, 0, 0, 0})));
  REQUIRE(n.has_value());
  CHECK_EQ(n->code, cdc::notify_network_connection);
  CHECK_EQ(n->value, 1);
  CHECK(!cdc::parse_notification(view(make({0xa1, 0, 1, 0, 0, 0, 0}))));       // short
  CHECK(!cdc::parse_notification(view(make({0x21, 0, 1, 0, 0, 0, 0, 0}))));    // direction
  CHECK(!cdc::parse_notification(view(make({0xa1, 0x2a, 0, 0, 0, 0, 8, 0})))); // no data
  CHECK(cdc::parse_notification(view(make({0xa1, 0x2a, 0, 0, 0, 0, 1, 0, 9}))));
}

// --- transfers -------------------------------------------------------------------------------

task<void> one(sim_host& h, pipe& p, lease l, io::cancel_token t, io::completion<std::size_t>& o) {
  o = co_await submit(h, p, std::move(l), t);
}

task<void> all3(task<void> a, task<void> b, task<void> c) {
  co_await when_all(std::move(a), std::move(b), std::move(c));
}

task<void> send_three(sim_host& h, pipe& out, lease a, lease b, lease c,
                      io::completion<std::size_t>& r1, io::completion<std::size_t>& r2,
                      io::completion<std::size_t>& r3) {
  co_await all3(one(h, out, std::move(a), {}, r1), one(h, out, std::move(b), {}, r2),
                one(h, out, std::move(c), {}, r3));
}

// Cancels `first` after 5 ms and `second` 5 ms later.
task<void> cancel_later(exec::executor& ex, io::cancel_source& first, io::cancel_source& second) {
  co_await ex.sleep_for(time::milliseconds(5));
  first.request_cancel();
  co_await ex.sleep_for(time::milliseconds(5));
  second.request_cancel();
}

task<void> request(sim_host& h, pipe& ep0, setup_packet s, lease l,
                   io::completion<std::size_t>& o) {
  o = co_await submit(h, ep0, s, std::move(l));
}

TEST_CASE("usb: transfers on one pipe run in order, one at a time") {
  bench b;
  b.hc.set_port_reset(true);
  b.hc.set_port_reset(false);
  b.fn.address = 3;
  b.fn.configuration = 2;
  b.fn.alternates[1] = 1;
  pipe out{3, 2, direction::out, transfer_type::bulk, 64, 0, speed::full};
  io::completion<std::size_t> r1{}, r2{}, r3{};
  auto frame = [&](std::uint8_t k) {
    lease l = b.pool.try_acquire();
    auto s = l.append(100);
    std::memset(s.data(), k, s.size());
    return l;
  };
  REQUIRE(b.run(send_three(b.hc, out, frame(1), frame(2), frame(3), r1, r2, r3)));
  CHECK_EQ(*r1.status, 100u);
  CHECK_EQ(*r3.status, 100u);
  REQUIRE(b.fn.from_host.size() == 3u);
  for (int i = 0; i < 3; ++i)
    CHECK_EQ(std::to_integer<int>(b.fn.from_host[i][0]), i + 1);
  CHECK_EQ(b.hc.max_running, 1u); // one pipe: never two at once
  CHECK(!out.busy);
}

// Destroys `waiting` before it runs, while its transfer does, or after `stop` has ended it;
// whether that panics, and says what was done.
enum class given_up { unstarted, running, canceled };
bool panics_given_up(bench& b, task<void> waiting, given_up when, io::cancel_source& stop) {
  const auto [aborted, text] = vtr::testing::panics_with([&] {
    if (when != given_up::unstarted) {
      waiting.handle().resume();
      b.hc.poll();
    }
    if (when == given_up::canceled) {
      stop.request_cancel();
      b.hc.poll();
      if (!waiting.done())
        std::abort(); // the child's: read as a panic, which is not expected here
    }
    waiting = {};
  });
  CHECK_EQ(aborted, text.contains("usb: a coroutine was destroyed while its transfer ran"));
  return aborted;
}

TEST_CASE("usb: destroying a coroutine panics while its transfer runs, not before or after") {
  for (const given_up when : {given_up::unstarted, given_up::running, given_up::canceled}) {
    bench b;
    b.hc.set_port_reset(true);
    b.hc.set_port_reset(false);
    b.fn.configuration = 2;
    b.fn.alternates[1] = 1;
    pipe in{0, 2, direction::in, transfer_type::bulk, 64, 0, speed::full};
    io::cancel_source stop;
    io::completion<std::size_t> r{};
    CHECK_EQ(panics_given_up(b, one(b.hc, in, b.pool.try_acquire(), stop.token(), r), when, stop),
             when == given_up::running);
  }
}

TEST_CASE("usb: destroying a coroutine panics while its ECM receive runs, not before or after") {
  for (const given_up when : {given_up::unstarted, given_up::running, given_up::canceled}) {
    ecm_fixture f;
    REQUIRE(f.ok);
    io::cancel_source stop;
    io::completion<std::size_t> r{};
    io::testing::caught thrown;
    CHECK_EQ(panics_given_up(f.b,
                             io::testing::receive_caught(f.e, f.b.pool.try_acquire(), &r, &thrown,
                                                         stop.token()),
                             when, stop),
             when == given_up::running);
  }
}

TEST_CASE("usb: destroying an ECM device panics while its receive runs") {
  ecm_fixture f;
  REQUIRE(f.ok);
  io::completion<std::size_t> r{};
  io::testing::caught thrown;
  const auto [aborted, text] = vtr::testing::panics_with([&] {
    auto waiting = io::testing::receive_caught(f.e, f.b.pool.try_acquire(), &r, &thrown);
    waiting.handle().resume();
    std::destroy_at(&f.e);
    std::_Exit(0);
  });
  CHECK(aborted);
  CHECK(text.contains("usb: an ECM device was destroyed while a transfer ran"));
}

TEST_CASE("usb: transfers wait for a free channel and cancel while waiting or running") {
  bench b({}, 1);
  b.hc.set_port_reset(true);
  b.hc.set_port_reset(false);
  b.fn.configuration = 2;
  b.fn.alternates[1] = 1;
  pipe in{0, 2, direction::in, transfer_type::bulk, 64, 0, speed::full};
  pipe out{0, 2, direction::out, transfer_type::bulk, 64, 0, speed::full};
  io::cancel_source stop_in, stop_out;
  io::completion<std::size_t> rin{}, rout{};
  lease o = b.pool.try_acquire();
  o.append(10);
  // The OUT is canceled first, waiting behind the running IN (never started); then the
  // IN, running (NAKed): halted.
  REQUIRE(b.run(all3(one(b.hc, in, b.pool.try_acquire(), stop_in.token(), rin),
                     one(b.hc, out, std::move(o), stop_out.token(), rout),
                     cancel_later(b.ex, stop_out, stop_in))));
  CHECK(!rin.status && rin.status.error() == io::error::canceled);
  CHECK(!rout.status && rout.status.error() == io::error::canceled);
  CHECK(!rin.buffer.empty());
  CHECK(!rout.buffer.empty());
  CHECK_EQ(b.hc.started, 1u); // the OUT never ran
  CHECK(b.fn.from_host.empty());
  CHECK(!in.busy && !out.busy);
}

TEST_CASE("usb: an IN transfer with less room than one packet is refused") {
  bench b;
  b.hc.set_port_reset(true);
  b.hc.set_port_reset(false);
  b.fn.configuration = 2;
  b.fn.alternates[1] = 1;
  pipe in{0, 2, direction::in, transfer_type::bulk, 64, 0, speed::full};
  fixed_buffer_pool<32, 1> tiny;
  io::completion<std::size_t> r{};
  REQUIRE(b.run(one(b.hc, in, tiny.try_acquire(), {}, r)));
  CHECK(!r.status && r.status.error() == io::error::invalid_argument);
  CHECK_EQ(in_request_size(in, 200), 192u);
  CHECK_EQ(in_request_size(in, 63), 0u);
}

TEST_CASE("usb: an interrupt endpoint's NAK completes with timed_out, a STALL with unsupported") {
  bench b;
  b.hc.set_port_reset(true);
  b.hc.set_port_reset(false);
  b.fn.configuration = 2;
  pipe irq{0, 1, direction::in, transfer_type::interrupt, 16, 5, speed::full};
  io::completion<std::size_t> r{};
  REQUIRE(b.run(one(b.hc, irq, b.pool.try_acquire(), {}, r)));
  CHECK(!r.status && r.status.error() == io::error::timed_out);
  b.fn.stall_bulk_in = true;
  b.fn.alternates[1] = 1;
  pipe in{0, 2, direction::in, transfer_type::bulk, 64, 0, speed::full};
  REQUIRE(b.run(one(b.hc, in, b.pool.try_acquire(), {}, r)));
  CHECK(!r.status && r.status.error() == io::error::unsupported);
}

TEST_CASE("usb: a transfer to an address nobody has fails with not_connected") {
  bench b;
  b.hc.set_port_reset(true);
  b.hc.set_port_reset(false);
  pipe ep0 = control_pipe(9, 64, speed::full);
  io::completion<std::size_t> r{};
  REQUIRE(b.run(
      request(b.hc, ep0, get_descriptor(descriptor::device, 0, 18), b.pool.try_acquire(), r)));
  CHECK(!r.status && r.status.error() == io::error::not_connected);
}

// --- enumeration -----------------------------------------------------------------------------

TEST_CASE("usb: root port reset and enumeration give the device its address") {
  bench b;
  device d;
  io::result<void> r = std::unexpected(io::error::closed);
  const auto t0 = b.w.now();
  REQUIRE(b.run(do_enumerate(b, 7, d, r)));
  REQUIRE(r.has_value());
  CHECK_EQ(d.address, 7);
  CHECK_EQ(b.fn.address, 7);
  CHECK_EQ(d.ep0.max_packet, 64);
  CHECK_EQ(d.descriptor.configurations, 2);
  CHECK(d.speed == speed::full);
  // The reset held 50 ms, 10 ms of recovery, 2 ms after SET_ADDRESS.
  CHECK((b.w.now() - t0).ns >= time::milliseconds(62).ns);
}

TEST_CASE("usb: enumeration with no device fails with not_connected") {
  bench b;
  b.hc.detach();
  device d;
  io::result<void> r{};
  REQUIRE(b.run(do_enumerate(b, 1, d, r)));
  CHECK(!r && r.error() == io::error::not_connected);
}

TEST_CASE("usb: enumeration refuses address 0 and 128") {
  bench b;
  for (std::uint8_t a : {std::uint8_t{0}, std::uint8_t{128}}) {
    device d;
    io::result<void> r{};
    REQUIRE(b.run(do_enumerate(b, a, d, r)));
    CHECK(!r && r.error() == io::error::invalid_argument);
  }
}

TEST_CASE("usb: enumeration reports a stalled descriptor request") {
  bench b;
  b.fn.stall_descriptor_type = descriptor::device;
  device d;
  io::result<void> r{};
  REQUIRE(b.run(do_enumerate(b, 1, d, r)));
  CHECK(!r && r.error() == io::error::unsupported);
}

TEST_CASE("usb: enumeration refuses a device descriptor that does not parse") {
  bench b;
  b.fn.device_descriptor[7] = std::byte{7};
  device d;
  io::result<void> r{};
  REQUIRE(b.run(do_enumerate(b, 1, d, r)));
  CHECK(!r && r.error() == io::error::io_failure);
}

TEST_CASE("usb: a device that never answers is given up at the request limit") {
  bench b;
  b.hc.hang = true;
  device d;
  io::result<void> r{};
  const auto t0 = b.w.now();
  REQUIRE(b.run(do_enumerate(b, 1, d, r)));
  CHECK(!r && r.error() == io::error::timed_out); // nobody canceled it
  CHECK((b.w.now() - t0).ns >= request_limit.ns);
  CHECK_EQ(b.hc.running(), 0u);
}

task<void> ask_until(bench& b, io::cancel_token stop, io::result<void>& out) {
  pipe p;
  p.max_packet = 64;
  const auto asked = co_await control(b.hc, b.ex, p, get_descriptor(descriptor::device, 0, 18),
                                      b.pool.try_acquire(), stop);
  out = asked.status ? io::result<void>{} : std::unexpected(asked.status.error());
}

TEST_CASE("usb: a request that its caller stops is canceled, and not timed out") {
  bench b;
  b.hc.hang = true;
  io::cancel_source stop;
  io::result<void> r{};
  b.w.after(time::seconds(1), [&] { stop.request_cancel(); });
  REQUIRE(b.run(ask_until(b, stop.token(), r)));
  CHECK(!r && r.error() == io::error::canceled);
}

task<void> configs(bench& b, device& d, std::uint8_t index, lease& buf,
                   io::result<configuration_header>& out) {
  io::result<void> r{};
  co_await do_enumerate(b, 1, d, r);
  if (!r) {
    out = std::unexpected(r.error());
    co_return;
  }
  out = co_await read_configuration(b.hc, b.ex, d, index, buf, {});
}

TEST_CASE("usb: read_configuration reads each configuration whole") {
  bench b;
  device d;
  lease buf = b.pool.try_acquire();
  io::result<configuration_header> h = std::unexpected(io::error::closed);
  REQUIRE(b.run(configs(b, d, 1, buf, h)));
  REQUIRE(h.has_value());
  CHECK_EQ(h->value, 2);
  CHECK_EQ(buf.size(), b.fn.configurations[1].size());
  CHECK(cdc::find_ecm(buf.bytes()).has_value());
}

TEST_CASE("usb: read_configuration refuses one larger than the buffer, or cut short") {
  bench b;
  device d;
  fixed_buffer_pool<64, 1> small;
  lease buf = small.try_acquire();
  io::result<configuration_header> h{};
  REQUIRE(b.run(configs(b, d, 1, buf, h)));
  CHECK(!h && h.error() == io::error::message_too_long);
  // The header claims more than the device then returns.
  bench c;
  auto& cfg = c.fn.configurations[1];
  cfg[2] = std::byte{static_cast<unsigned char>(cfg.size() + 4)};
  lease buf2 = c.pool.try_acquire();
  REQUIRE(c.run(configs(c, d, 1, buf2, h)));
  CHECK(!h && h.error() == io::error::io_failure);
}

// --- ECM -------------------------------------------------------------------------------------

TEST_CASE("usb: ECM comes up on the second configuration with the MAC from its string") {
  ecm_fixture f;
  REQUIRE(f.ok);
  CHECK(f.e.ready());
  CHECK(f.e.mac() == (io::mac_address{{0x02, 0x76, 0x74, 0x72, 0x00, 0x02}}));
  CHECK_EQ(f.b.fn.configuration, 2);
  CHECK_EQ(f.b.fn.alternates[1], 1);
  CHECK_EQ(f.b.fn.filter, cdc::filter_directed | cdc::filter_broadcast | cdc::filter_all_multicast);
  CHECK_EQ(f.e.capabilities().mtu, 1500);
  CHECK_EQ(f.e.receive_room(), 1600u);
}

TEST_CASE("usb: ECM uses a device that refuses the packet filter") {
  ecm_model::options o;
  o.refuse_filter = true;
  ecm_fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.e.stats().filter_refused, 1u);
}

TEST_CASE("usb: ECM refuses a MAC string that does not parse") {
  ecm_model::options o;
  o.mac_string = "not-a-mac!!!";
  ecm_fixture f(o);
  CHECK(!f.ok);
  CHECK(f.err == io::error::io_failure);
  CHECK(!f.e.ready());
}

TEST_CASE("usb: ECM passes the packet contract") {
  for (const char* name : io::testing::packet_case_names) {
    ecm_fixture f;
    REQUIRE(f.ok);
    const auto r = io::testing::run_packet_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  %s: %s\n", r.suite_case, r.expr);
    CHECK(r.ok());
  }
}

TEST_CASE("usb: ECM sends a zero-length packet after a frame of whole packets") {
  ecm_fixture f;
  REQUIRE(f.ok);
  REQUIRE(f.send(128, 1));
  REQUIRE(f.send(60, 2));
  f.settle();
  REQUIRE(f.b.fn.from_host.size() == 2u); // without the ZLP the two would run together
  CHECK_EQ(f.b.fn.from_host[0].size(), 128u);
  CHECK_EQ(f.b.fn.from_host[1].size(), 60u);
  CHECK_EQ(f.b.fn.zero_length_out, 1u);
  CHECK_EQ(f.e.stats().tx_zero_length, 1u);
  CHECK_EQ(f.e.tx_in_flight(), 0u);
}

TEST_CASE("usb: ECM receives a frame of whole packets ended by a zero-length packet") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.to_host.push_back(f.frame(128, 3));
  f.b.fn.to_host.push_back(f.frame(70, 4));
  auto r = f.receive_now();
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 128u);
  r = f.receive_now();
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 70u);
  CHECK_EQ(std::to_integer<int>(r.buffer.bytes()[0]), 4);
  CHECK_EQ(f.e.stats().rx_empty, 0u);
}

TEST_CASE("usb: ECM drops runts, empty transfers and over-long frames, then delivers") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.raw_to_host.push_back(f.frame(10, 0)); // a runt (short packet)
  f.b.fn.raw_to_host.push_back({});             // an empty transfer
  for (int i = 0; i < 25; ++i)                  // 1600 bytes without a short packet
    f.b.fn.raw_to_host.push_back(f.frame(64, 0));
  f.b.fn.raw_to_host.push_back(f.frame(64, 0)); // still the same over-long frame
  f.b.fn.raw_to_host.push_back(f.frame(5, 0));  // its end
  f.b.fn.to_host.push_back(f.frame(100, 9));
  auto r = f.receive_now();
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 100u);
  CHECK_EQ(std::to_integer<int>(r.buffer.bytes()[0]), 9);
  CHECK_EQ(f.e.stats().rx_runts, 1u);
  CHECK_EQ(f.e.stats().rx_empty, 1u);
  CHECK_EQ(f.e.stats().rx_too_long, 1u);
  CHECK_EQ(f.e.stats().rx_frames, 1u);
}

TEST_CASE("usb: ECM refuses a receive lease too small for a frame") {
  ecm_fixture f;
  REQUIRE(f.ok);
  fixed_buffer_pool<1536, 1> small;
  io::completion<std::size_t> r{};
  io::testing::caught thrown;
  REQUIRE(f.b.run(ecm_fixture::receive_for(f.b.ex, f.e, small.try_acquire(), time::milliseconds(50),
                                           r, thrown)));
  CHECK(thrown ==
        io::testing::caught{io::testing::thrown::invalid_argument, io::error::invalid_argument});
  CHECK_EQ(small.available(), 1u); // the lease went back as the exception left
}

TEST_CASE("usb: ECM refuses frames when every slot is in flight, and sizes out of range") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.hc.hang = true;
  int sent = 0;
  while (f.e.has_room(1) == f.send(100, 1) && f.e.tx_in_flight() != 8)
    ++sent;
  CHECK_EQ(sent, 7);
  CHECK(!f.e.has_room(1) && !f.send(100, 1));
  CHECK_EQ(f.e.stats().tx_full, 1u);
  const io::testing::caught refused{io::testing::thrown::invalid_argument,
                                    io::error::invalid_argument};
  CHECK(io::testing::caught_from([&] { (void)f.send(1515, 1); }) == refused);
  lease empty = f.b.pool.try_acquire();
  CHECK(io::testing::caught_from([&] { (void)f.e.try_transmit(std::move(empty)); }) == refused);
  f.b.hc.hang = false;
  f.settle();
  CHECK_EQ(f.e.tx_in_flight(), 0u);
  CHECK_EQ(f.b.fn.from_host.size(), 8u);
  // A frame of whole packets needs two slots: with one left it is refused.
  f.b.hc.hang = true;
  for (int i = 0; i < 7; ++i)
    REQUIRE(f.send(100, 1));
  CHECK(!f.send(128, 1));
  CHECK(f.send(100, 1));
  f.b.hc.hang = false;
  f.settle();
}

TEST_CASE("usb: ECM counts failed sends and frees their slots") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.error_bulk_out = true;
  REQUIRE(f.send(100, 1));
  f.settle();
  CHECK_EQ(f.e.stats().tx_errors, 1u);
  CHECK_EQ(f.e.tx_in_flight(), 0u);
  CHECK_EQ(f.b.pool.available(), f.b.pool.count()); // the lease went back
}

TEST_CASE("usb: ECM receive throws io_failure with the transfer's error, and cancels") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.stall_bulk_in = true;
  auto r = f.receive_now(); // stalled again after the clear: the device's failure
  CHECK(f.thrown == io::testing::caught{io::testing::thrown::io_failure, io::error::unsupported});
  CHECK_EQ(f.e.stats().rx_errors, 1u);
  f.b.fn.stall_bulk_in = false;
  r = f.receive_now(); // nothing comes: the deadline cancels it
  CHECK(!r.status && r.status.error() == io::error::canceled);
  CHECK(!r.buffer.empty());
}

TEST_CASE("usb: an ECM receive canceled inside a frame does not leave its rest as the next frame") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.to_host.push_back(f.frame(300, 1));
  io::cancel_source stop;
  io::completion<std::size_t> cut{std::unexpected(io::error::closed), {}};
  io::testing::caught thrown{};
  start_detached(
      io::testing::receive_caught(f.e, f.b.pool.try_acquire(), &cut, &thrown, stop.token()),
      nullptr);
  const std::uint64_t before = f.b.hc.packets;
  for (int i = 0; i < 10 && f.b.hc.packets < before + 2; ++i)
    (void)f.b.hc.poll();
  REQUIRE(f.b.hc.packets == before + 2); // two packets of five
  stop.request_cancel();
  f.settle();
  CHECK(!cut.status && cut.status.error() == io::error::canceled);
  f.b.fn.to_host.push_back(f.frame(100, 9));
  const auto next = f.receive_now();
  REQUIRE(next.status.has_value());
  CHECK_EQ(*next.status, 100u);
  CHECK(next.buffer.bytes()[0] == std::byte{9});
  CHECK_EQ(f.e.stats().rx_frames, 1u);
  CHECK_EQ(f.e.stats().rx_discarded, 1u);
}

TEST_CASE("usb: ECM before its first start is not connected, so that a receive loop waits for it") {
  bench b;
  ecm e(b.hc, b.ex);
  const io::testing::caught absent{io::testing::thrown::io_failure, io::error::not_connected};
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  io::testing::caught thrown{};
  REQUIRE(b.run(ecm_fixture::receive_for(b.ex, e, b.pool.try_acquire(), time::milliseconds(50), out,
                                         thrown)));
  CHECK(thrown == absent);
  lease frame = b.pool.try_acquire();
  (void)frame.append(60);
  CHECK(io::testing::caught_from([&] { (void)e.try_transmit(std::move(frame)); }) == absent);
  CHECK_EQ(b.pool.available(), b.pool.count());
}

TEST_CASE("usb: ECM refuses receives and sends at once once a transfer found it gone") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.hc.detach();
  const io::testing::caught lost{io::testing::thrown::io_failure, io::error::not_connected};
  (void)f.receive_now(); // its transfer fails: not_connected, the function gone
  CHECK(f.thrown == lost);
  CHECK(f.e.gone());
  CHECK_EQ(f.e.stats().rx_errors, 1u);
  (void)f.receive_now(); // refused before a transfer: nothing more counted
  CHECK(f.thrown == lost);
  CHECK_EQ(f.e.stats().rx_errors, 1u);
  CHECK(io::testing::caught_from([&] { (void)f.send(60, 1); }) == lost);
  CHECK_EQ(f.b.pool.available(), f.b.pool.count());
}

// The link script: the notifications queued before it are read, `connected` is queued at
// 350 ms, the reader is stopped at 700 ms; every 10 ms what link_changed() reports is
// recorded.
task<void> link_reconnect(ecm_fixture& f, io::cancel_source& stop) {
  co_await f.b.ex.sleep_for(time::milliseconds(350));
  f.b.fn.notify_connection(true);
  co_await f.b.ex.sleep_for(time::milliseconds(350));
  stop.request_cancel();
}
task<void> link_watch(ecm_fixture& f, std::vector<bool>& seen) {
  for (int i = 0; i < 75; ++i) {
    co_await f.b.ex.sleep_for(time::milliseconds(10));
    if (auto c = f.e.link_changed())
      seen.push_back(*c);
  }
}
task<void> link_script(ecm_fixture& f, io::cancel_source& stop, std::vector<bool>& seen) {
  co_await when_all(f.e.run(stop.token()), link_reconnect(f, stop), link_watch(f, seen));
}

TEST_CASE("usb: ECM link notifications report each change once") {
  ecm_fixture f;
  REQUIRE(f.ok);
  CHECK(f.e.link_up());
  CHECK(!f.e.link_changed());
  io::cancel_source stop;
  f.b.fn.notify_connection(false);
  f.b.fn.notify_connection(false); // the same state again: no change
  std::vector<bool> seen;
  REQUIRE(f.b.run(link_script(f, stop, seen)));
  REQUIRE(seen.size() == 2u);
  CHECK(!seen[0]);
  CHECK(seen[1]);
  CHECK(f.e.link_up());
  CHECK_EQ(f.e.stats().link_changes, 2u);
  CHECK_EQ(f.e.stats().notify_errors, 0u);
}

task<void> link_unwatched(ecm_fixture& f, io::cancel_source& stop) {
  co_await when_all(f.e.run(stop.token()), link_reconnect(f, stop));
}

TEST_CASE("usb: an ECM link that goes down and up between two calls is reported as both") {
  ecm_fixture f;
  REQUIRE(f.ok);
  io::cancel_source stop;
  f.b.fn.notify_connection(false);
  REQUIRE(f.b.run(link_unwatched(f, stop)));
  CHECK_EQ(f.e.stats().link_changes, 2u);
  CHECK(f.e.link_changed() == std::optional<bool>(false));
  CHECK(f.e.link_changed() == std::optional<bool>(true));
  CHECK(!f.e.link_changed());
}

TEST_CASE("usb: ECM counts a notification that does not parse and keeps reading") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.notifications.push_back(make({0x21, 0, 0, 0, 0, 0, 0, 0}));
  f.b.fn.notify_connection(false);
  io::cancel_source stop;
  std::vector<bool> seen;
  REQUIRE(f.b.run(link_script(f, stop, seen)));
  CHECK_EQ(f.e.stats().notify_errors, 1u);
  CHECK_EQ(f.e.stats().link_changes, 2u);
}

TEST_CASE("usb: ECM without a notification endpoint stays up and run returns") {
  ecm_model::options o;
  o.notify_endpoint = false;
  ecm_fixture f(o);
  REQUIRE(f.ok);
  REQUIRE(f.b.run(f.e.run({})));
  CHECK(f.e.link_up());
}

// --- hubs -----------------------------------------------------------------------------------

using usb::testing::hub_model;
using hub = hub_device<sim_host, exec::executor, buffer_pool>;

TEST_CASE("usb: hub descriptor and port status parse, and refuse what they cannot use") {
  CHECK(!parse_hub_descriptor(view(make({9, 0x29, 4, 9, 0, 10}))));     // short
  CHECK(!parse_hub_descriptor(view(make({9, 0x29, 4, 9, 0, 10, 0}))));  // bLength past the end
  CHECK(!parse_hub_descriptor(view(make({7, 0x02, 4, 9, 0, 10, 0}))));  // not a hub's
  CHECK(!parse_hub_descriptor(view(make({7, 0x29, 0, 9, 0, 10, 0}))));  // no ports
  CHECK(!parse_hub_descriptor(view(make({7, 0x29, 16, 9, 0, 10, 0})))); // past 15
  const auto d = parse_hub_descriptor(view(make({9, 0x29, 4, 0x09, 0, 10, 0, 0, 0xff})));
  REQUIRE(d.has_value());
  CHECK_EQ(d->ports, 4);
  CHECK_EQ(d->power_on_2ms, 10);
  CHECK(!parse_port_status(view(make({1, 0, 0}))));
  const auto s = parse_port_status(view(make({0x03, 0x03, 0x11, 0x00})));
  REQUIRE(s.has_value());
  CHECK(s->connected());
  CHECK(s->enabled());
  CHECK(s->powered());
  CHECK(s->speed() == usb::speed::low);
  CHECK(s->reset_changed());
  CHECK(s->connection_changed());
  CHECK(parse_port_status(view(make({0x03, 0x04, 0, 0})))->speed() == usb::speed::high);
}

// The hub on the root port (address 1), the function on hub port `port` (address 2).
struct hub_bench {
  explicit hub_bench(std::uint8_t port = 2) : b(), h(b.hc, b.ex, b.pool) {
    b.hc.attach(&hm);
    hm.plug(port, &b.fn);
  }
  bench b;
  hub_model hm;
  hub h;
  device hd, d;
};

task<void> hub_up(hub_bench& x, io::result<void>& out) {
  co_await do_enumerate(x.b, 1, x.hd, out);
  if (!out)
    co_return;
  out = co_await x.h.start(x.hd, {});
}

task<void> behind_hub(hub_bench& x, std::uint8_t port, io::result<void>& out) {
  co_await hub_up(x, out);
  if (!out)
    co_return;
  auto s = co_await x.h.reset_port(port, {});
  if (!s) {
    out = std::unexpected(s.error());
    co_return;
  }
  lease scratch = x.b.pool.try_acquire();
  out = co_await enumerate(x.b.hc, x.b.ex, *s, 2, scratch, x.d, {});
}

TEST_CASE("usb: a hub powers its ports and a device behind it enumerates") {
  hub_bench x;
  io::result<void> r = std::unexpected(io::error::closed);
  const auto t0 = x.b.w.now();
  REQUIRE(x.b.run(behind_hub(x, 2, r)));
  REQUIRE(r.has_value());
  CHECK_EQ(x.h.ports(), 4);
  for (std::uint8_t p = 1; p <= 4; ++p)
    CHECK(x.hm.port_[p].powered);
  CHECK_EQ(x.hm.resets, 1u);
  CHECK_EQ(x.hm.address, 1);
  CHECK_EQ(x.b.fn.address, 2);
  CHECK_EQ(x.d.descriptor.vendor, 0x0525);
  CHECK(!x.hm.port_[2].c_reset);      // acknowledged
  CHECK(!x.hm.port_[2].c_connection); // and the connection change before the reset
  // Power-on (10 x 2 ms) and the device's 100 ms were waited for.
  CHECK(x.b.w.now() - t0 >= time::milliseconds(120));
}

TEST_CASE("usb: destroying a hub panics while a request of it runs") {
  hub_bench x;
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(x.b.run(hub_up(x, r)));
  REQUIRE(r.has_value());
  const auto [aborted, text] = vtr::testing::panics_with([&] {
    auto asking = x.h.port_status(1, {});
    asking.handle().resume();
    std::destroy_at(&x.h);
    std::_Exit(0);
  });
  CHECK(aborted);
  CHECK(text.contains("usb: a hub was destroyed while a request ran"));
}

namespace {
// Goes on until everything waits for a time.
void run_to_a_wait(bench& b) {
  while (b.ex.run_ready(64) > 0 || b.hc.poll()) {
  }
}
bool panics_destroyed(hub& h) {
  const auto [aborted, text] = vtr::testing::panics_with([&] {
    std::destroy_at(&h);
    std::_Exit(0);
  });
  return aborted && text.contains("usb: a hub was destroyed while a request ran");
}
} // namespace

TEST_CASE("usb: destroying a hub panics while a port's reset waits for its time") {
  hub_bench x;
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(x.b.run(hub_up(x, r)));
  REQUIRE(r.has_value());
  CHECK(!x.h.busy());
  {
    const auto resetting = x.h.reset_port(2, {});
    resetting.handle().resume();
    run_to_a_wait(x.b);
    CHECK(!x.hd.ep0.busy); // no request runs
    CHECK(!resetting.done());
    CHECK(x.h.busy());
    CHECK(panics_destroyed(x.h));
  }
  CHECK(!x.h.busy()); // it went with the coroutine

  io::cancel_source stop;
  lease scratch = x.b.pool.try_acquire();
  const auto bringing_up = x.h.enumerate_port(2, 2, scratch, x.d, stop.token());
  bringing_up.handle().resume();
  run_to_a_wait(x.b);
  stop.request_cancel(); // the reset's coroutine ends, and the port is given its time
  run_to_a_wait(x.b);
  CHECK(!x.hd.ep0.busy);
  CHECK(!bringing_up.done());
  CHECK(panics_destroyed(x.h));
}

TEST_CASE("usb: ECM behind a hub passes the packet contract's transmit and receive") {
  hub_bench x;
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(x.b.run(behind_hub(x, 2, r)));
  REQUIRE(r.has_value());
  ecm e(x.b.hc, x.b.ex);
  lease buf = x.b.pool.try_acquire();
  std::optional<cdc::ecm_function> f;
  auto find = [](hub_bench& hb, lease& l, std::optional<cdc::ecm_function>& out) -> task<void> {
    for (std::uint8_t i = 0; i < hb.d.descriptor.configurations && !out; ++i)
      if (co_await read_configuration(hb.b.hc, hb.b.ex, hb.d, i, l, {}))
        out = cdc::find_ecm(l.bytes());
  };
  REQUIRE(x.b.run(find(x, buf, f)));
  REQUIRE(f.has_value());
  io::result<void> up = std::unexpected(io::error::closed);
  auto start = [](ecm& dev, device& d, cdc::ecm_function fn, lease l,
                  io::result<void>& o) -> task<void> {
    o = co_await dev.start(d, fn, std::move(l), {});
  };
  REQUIRE(x.b.run(start(e, x.d, *f, std::move(buf), up)));
  REQUIRE(up.has_value());
  lease out = x.b.pool.try_acquire();
  std::memset(out.append(60).data(), 0x5a, 60);
  REQUIRE(e.try_transmit(std::move(out)).has_value());
  x.b.fn.to_host.push_back(testing_bytes(70, std::byte{0x33}));
  io::completion<std::size_t> c{};
  auto rx = [](ecm& dev, lease l, io::completion<std::size_t>& o) -> task<void> {
    o = co_await dev.receive(std::move(l));
  };
  REQUIRE(x.b.run(rx(e, x.b.pool.try_acquire(), c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(*c.status, 70u);
  REQUIRE(x.b.fn.from_host.size() == 1u);
  CHECK_EQ(x.b.fn.from_host[0].size(), 60u);
}

task<void> reset_one(hub_bench& x, std::uint8_t port, io::result<speed>& out) {
  io::result<void> r{};
  co_await hub_up(x, r);
  if (!r) {
    out = std::unexpected(r.error());
    co_return;
  }
  out = co_await x.h.reset_port(port, {});
}

TEST_CASE("usb: a hub port without a device, or out of range, is refused") {
  hub_bench x;
  io::result<speed> s = speed::full;
  REQUIRE(x.b.run(reset_one(x, 3, s)));
  CHECK(!s && s.error() == io::error::not_connected);
  REQUIRE(x.b.run(reset_one(x, 5, s)));
  CHECK(!s && s.error() == io::error::invalid_argument);
  CHECK_EQ(x.hm.resets, 0u);
}

TEST_CASE("usb: a hub port reset that never finishes is given up") {
  hub_bench x;
  x.hm.reset_sticks = true;
  io::result<speed> s = speed::full;
  REQUIRE(x.b.run(reset_one(x, 2, s)));
  CHECK(!s && s.error() == io::error::io_failure);
  CHECK(x.hm.port_[2].resetting);
  // Every poll was spent before giving up (not one look and out).
  CHECK(x.hm.status_reads >= static_cast<unsigned>(hub_reset_polls));
}

TEST_CASE("usb: a hub port reset that takes several polls is waited for") {
  hub_bench x;
  x.hm.reset_polls = 4;
  io::result<speed> s = std::unexpected(io::error::closed);
  REQUIRE(x.b.run(reset_one(x, 2, s)));
  REQUIRE(s.has_value());
  CHECK(*s == speed::full);
  CHECK(x.hm.port_[2].enabled);
  CHECK(!x.hm.port_[2].c_reset);
}

TEST_CASE("usb: a hub port its reset leaves disabled is refused") {
  hub_bench x;
  x.hm.reset_disables = true;
  io::result<speed> s = speed::full;
  REQUIRE(x.b.run(reset_one(x, 2, s)));
  CHECK(!s && s.error() == io::error::io_failure);
  CHECK(!x.hm.port_[2].c_reset); // the change was still acknowledged
}

TEST_CASE("usb: a low-speed device behind a full-speed hub is unsupported") {
  hub_bench x;
  x.b.fn.speed = speed::low;
  io::result<speed> s = speed::full;
  REQUIRE(x.b.run(reset_one(x, 2, s)));
  CHECK(!s && s.error() == io::error::unsupported);
}

TEST_CASE("usb: hub start refuses a device that is not a hub, and a stalled descriptor") {
  bench b; // the ECM function on the root port
  device d;
  io::result<void> r{};
  REQUIRE(b.run(do_enumerate(b, 1, d, r)));
  REQUIRE(r.has_value());
  hub h(b.hc, b.ex, b.pool);
  auto start = [](hub& hb, device& dv, io::result<void>& o) -> task<void> {
    o = co_await hb.start(dv, {});
  };
  REQUIRE(b.run(start(h, d, r)));
  CHECK(!r && r.error() == io::error::unsupported);
  CHECK(!h.ready());
  hub_bench x;
  x.hm.stall_hub_descriptor = true;
  io::result<void> r2{};
  REQUIRE(x.b.run(hub_up(x, r2)));
  CHECK(!r2 && r2.error() == io::error::unsupported);
  CHECK(!x.h.ready());
}

// Review P13BU-1: rpi.cpp's port loop (enumerate_port at 1 + p, move on when that fails).
// A device on port 1 that fails enumeration before SET_ADDRESS would stay on an enabled
// port at address 0, so the function on port 2 could not be reached at 0: enumerate_port
// disables the port of a device that failed.
task<void> rpi_port_loop(hub_bench& x, std::uint8_t& found_on) {
  io::result<void> r{};
  co_await hub_up(x, r);
  if (!r)
    co_return;
  lease scratch = x.b.pool.try_acquire();
  for (std::uint8_t p = 1; p <= x.h.ports(); ++p) {
    if (!co_await x.h.enumerate_port(p, static_cast<std::uint8_t>(1 + p), scratch, x.d, {}))
      continue;
    found_on = p;
    co_return;
  }
}

TEST_CASE("usb: review P13BU-1 a device failing enumeration does not hide the next port") {
  hub_bench x(2); // the good function on port 2
  ecm_model bad;  // port 1: stalls GET_DESCRIPTOR(device), so it keeps address 0
  bad.stall_descriptor_type = descriptor::device;
  x.hm.plug(1, &bad);
  std::uint8_t found_on = 0;
  REQUIRE(x.b.run(rpi_port_loop(x, found_on)));
  CHECK_EQ(found_on, 2);
  CHECK_EQ(x.b.fn.address, 3);
  CHECK(!x.hm.port_[1].enabled); // the failed device's port was disabled
  CHECK_EQ(bad.address, 0);
}

TEST_CASE("usb: hub disable_port refuses a port out of range, and before start") {
  hub_bench x;
  auto dis = [](hub& h, std::uint8_t p, io::result<void>& o) -> task<void> {
    o = co_await h.disable_port(p, {});
  };
  io::result<void> r{};
  REQUIRE(x.b.run(dis(x.h, 1, r)));
  CHECK(!r && r.error() == io::error::closed);
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(x.b.run(hub_up(x, up)));
  REQUIRE(up.has_value());
  REQUIRE(x.b.run(dis(x.h, 5, r)));
  CHECK(!r && r.error() == io::error::invalid_argument);
  REQUIRE(x.b.run(dis(x.h, 2, r)));
  CHECK(r.has_value());
}

task<void> two_polls(hub_bench& x, io::result<port_state>& a, io::result<port_state>& b) {
  auto poll = [](hub& h, io::result<port_state>& o) -> task<void> {
    o = co_await h.port_status(2, {});
  };
  co_await when_all(poll(x.h, a), poll(x.h, b));
}

TEST_CASE("usb: overlapping hub requests each have a buffer of their own") {
  hub_bench x;
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(x.b.run(hub_up(x, up)));
  REQUIRE(up.has_value());
  CHECK_EQ(x.b.pool.available(), x.b.pool.count()); // the hub keeps none
  io::result<port_state> a = std::unexpected(io::error::closed),
                         b = std::unexpected(io::error::closed);
  REQUIRE(x.b.run(two_polls(x, a, b)));
  REQUIRE(a.has_value());
  CHECK(a->connected());
  REQUIRE(b.has_value());
  CHECK(b->connected());
  CHECK_EQ(x.b.pool.available(), x.b.pool.count());
}

// Review P13BU-4: a bulk IN endpoint that stalled once (halted until CLEAR_FEATURE
// (ENDPOINT_HALT), USB 2.0 9.4.5) is never cleared: every later receive fails.
struct halting_ecm : ecm_model {
  bool halted = false;
  usb::testing::reply in(std::uint8_t ep, std::size_t max, testing_bytes& data) override {
    if (ep == 2 && halted)
      return usb::testing::reply::stall;
    return ecm_model::in(ep, max, data);
  }
  usb::testing::reply control(const setup_packet& s, std::span<const std::byte> out,
                              testing_bytes& in) override {
    if (s.request == request::clear_feature && s.request_type == request_type::to_endpoint &&
        s.value == feature_endpoint_halt && s.index == 0x82)
      halted = false;
    return ecm_model::control(s, out, in);
  }
};

TEST_CASE("usb: review P13BU-4 a bulk IN endpoint that halted once recovers") {
  bench b;
  halting_ecm hfn;
  b.hc.attach(&hfn);
  device d;
  ecm e(b.hc, b.ex);
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(b.run(bring_up(b, d, e, r)));
  REQUIRE(r.has_value());
  hfn.halted = true; // one STALL (a device-side error), then a frame waiting
  hfn.to_host.push_back(testing_bytes(60, std::byte{0x11}));
  io::completion<std::size_t> c{};
  auto rx = [](ecm& dev, lease l, io::completion<std::size_t>& o) -> task<void> {
    o = co_await dev.receive(std::move(l));
  };
  // What receive_loop does: on an error, back off and receive again (three tries here).
  bool got = false;
  for (int i = 0; i < 3 && !got; ++i) {
    REQUIRE(b.run(rx(e, b.pool.try_acquire(), c)));
    got = c.status.has_value();
  }
  CHECK(got);
}

TEST_CASE("usb: ECM clears a halted bulk IN once per receive and resets its toggle") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.halted_in = true;
  f.b.fn.to_host.push_back(f.frame(60, 5));
  auto r = f.receive_now();
  REQUIRE(r.status.has_value()); // recovered within the one receive
  CHECK_EQ(*r.status, 60u);
  CHECK_EQ(f.b.fn.halts_cleared, 1u);
  CHECK_EQ(f.e.stats().halts, 1u);
  CHECK_EQ(f.e.stats().rx_errors, 0u);
  // An endpoint that stalls again after the clear fails the receive: no endless loop.
  f.b.fn.stall_bulk_in = true;
  r = f.receive_now();
  CHECK(!r.status && r.status.error() == io::error::unsupported);
  CHECK_EQ(f.b.fn.halts_cleared, 2u);
  CHECK_EQ(f.e.stats().rx_errors, 1u);
}

TEST_CASE("usb: ECM clears a halted bulk OUT endpoint and sends again") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.halted_out = true;
  REQUIRE(f.send(60, 1)); // stalls: lost, and the halt is cleared
  REQUIRE(f.send(61, 2)); // queued behind it: stalls too, or goes after the clear
  f.settle();
  CHECK_EQ(f.b.fn.halts_cleared, 1u);
  CHECK_EQ(f.e.stats().halts, 1u);
  CHECK(f.e.stats().tx_errors >= 1u);
  CHECK_EQ(f.e.tx_in_flight(), 0u);
  const std::size_t before = f.b.fn.from_host.size();
  REQUIRE(f.send(70, 3));
  f.settle();
  REQUIRE(f.b.fn.from_host.size() == before + 1);
  CHECK_EQ(f.b.fn.from_host.back().size(), 70u);
}

TEST_CASE("usb: ECM clears a halted notification endpoint and reads on") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.notify_connection(false); // with the script's, three: DATA1 is next at the halt
  f.b.fn.notify_connection(false);
  io::cancel_source stop, stop_again;
  std::vector<bool> seen, seen_again;
  REQUIRE(f.b.run(link_script(f, stop, seen)));
  f.b.fn.halted_notify = true;
  f.b.fn.notify_connection(false);
  REQUIRE(f.b.run(link_script(f, stop_again, seen_again)));
  CHECK_EQ(f.b.fn.halts_cleared, 1u);
  CHECK_EQ(f.e.stats().halts, 1u);
  CHECK_EQ(f.b.hc.toggle_mismatches, 0u);
  CHECK_EQ(f.e.stats().link_changes, 4u); // down, then up again, twice
}

// Review P13BU-2: the notification buffer is an interrupt IN's DMA target; on a
// non-coherent controller it must be whole cache lines no CPU-written field shares.
TEST_CASE("usb: review P13BU-2 every IN buffer the ECM driver gives is whole cache lines") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.hc.check_dma_lines = true;
  f.b.fn.notify_connection(false);
  f.b.fn.to_host.push_back(f.frame(60, 1));
  auto r = f.receive_now();
  REQUIRE(r.status.has_value());
  io::cancel_source stop;
  std::vector<bool> seen;
  REQUIRE(f.b.run(link_script(f, stop, seen)));
  CHECK_EQ(f.e.stats().link_changes, 2u);
  CHECK_EQ(f.b.hc.dma_line_faults, 0u);
}

// Review P13BU-5: an over-long frame of several full transfers is dropped up to its short
// packet, each transfer counted; one that never ends fails the receive at discard_limit.
TEST_CASE("usb: review P13BU-5 an over-long frame is dropped whole, and an endless one ends") {
  ecm_fixture f;
  REQUIRE(f.ok);
  // 64 full packets (two full transfers: a 2048-byte lease asks for 32 packets), then a
  // 50-byte tail that would pass for a frame of its own.
  constexpr unsigned per_transfer = 2048 / 64;
  for (unsigned i = 0; i < 2 * per_transfer; ++i)
    f.b.fn.raw_to_host.push_back(f.frame(64, 0));
  f.b.fn.raw_to_host.push_back(f.frame(50, 0x77));
  f.b.fn.to_host.push_back(f.frame(100, 9));
  auto r = f.receive_now(time::milliseconds(200));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 100u);
  CHECK_EQ(std::to_integer<int>(r.buffer.bytes()[0]), 9);
  CHECK_EQ(f.e.stats().rx_too_long, 1u);
  CHECK_EQ(f.e.stats().rx_discarded, 3u);
  CHECK_EQ(f.e.stats().rx_frames, 1u);
  // A frame that never ends: the receive gives up after discard_limit transfers.
  for (unsigned i = 0; i < (cdc::discard_limit + 2) * per_transfer; ++i)
    f.b.fn.raw_to_host.push_back(f.frame(64, 0));
  r = f.receive_now(time::seconds(5));
  CHECK(!r.status && r.status.error() == io::error::message_too_long);
  CHECK_EQ(f.e.stats().rx_too_long, 2u);
  CHECK_EQ(f.e.stats().rx_discarded, 3u + cdc::discard_limit);
}

// Review P13BU-3: the device connects some time after the port is powered; the root port
// waits for it and its debounce, within root_connect_limit.
task<void> attach_after(bench& b, usb::testing::function* fn, time::duration after) {
  co_await b.ex.sleep_for(after);
  b.hc.attach(fn);
}
task<void> late_enumerate(bench& b, device& d, io::result<void>& out, time::instant& reset_at) {
  auto s = co_await reset_root_port(b.hc, b.ex, {});
  reset_at = b.w.now();
  if (!s) {
    out = std::unexpected(s.error());
    co_return;
  }
  lease scratch = b.pool.try_acquire();
  out = co_await enumerate(b.hc, b.ex, *s, 1, scratch, d, {});
}
task<void> connect_late(bench& b, device& d, io::result<void>& out, time::instant& reset_at) {
  co_await when_all(attach_after(b, &b.fn, time::milliseconds(300)),
                    late_enumerate(b, d, out, reset_at));
}

TEST_CASE("usb: review P13BU-3 the root port waits for a late connect and its debounce") {
  bench b;
  b.hc.detach();
  device d;
  io::result<void> r = std::unexpected(io::error::closed);
  time::instant reset_at{};
  const auto t0 = b.w.now();
  REQUIRE(b.run(connect_late(b, d, r, reset_at)));
  REQUIRE(r.has_value());
  CHECK_EQ(b.fn.address, 1);
  // Connected at 300 ms; the reset (50 ms, then 10 ms recovery) after 100 ms of debounce.
  CHECK(reset_at - t0 >= time::milliseconds(300 + 100 + 50));
  // Nobody connects: given up at the limit, not before.
  bench n;
  n.hc.detach();
  const auto n0 = n.w.now();
  REQUIRE(n.run(late_enumerate(n, d, r, reset_at)));
  CHECK(!r && r.error() == io::error::not_connected);
  CHECK(n.w.now() - n0 >= root_connect_limit);
}

// Review P13BU-15: the full device descriptor must agree with the first eight bytes on
// bMaxPacketSize0 (the control pipe was sized from them).
struct fickle_ecm : ecm_model {
  usb::testing::reply control(const setup_packet& s, std::span<const std::byte> out,
                              testing_bytes& in) override {
    const auto r = ecm_model::control(s, out, in);
    if (s.request == request::get_descriptor && (s.value >> 8) == descriptor::device &&
        s.length > 8 && in.size() > 7)
      in[7] = std::byte{32};
    return r;
  }
};

TEST_CASE("usb: enumeration refuses a device whose descriptors disagree on bMaxPacketSize0") {
  bench b;
  fickle_ecm ff;
  b.hc.attach(&ff);
  device d;
  io::result<void> r{};
  REQUIRE(b.run(do_enumerate(b, 1, d, r)));
  CHECK(!r && r.error() == io::error::io_failure);
}

TEST_CASE("usb: Clear_TT_Buffer names a packet by its endpoint, its device and its direction") {
  // Table 11-15's wValue: endpoint 3..0, address 10..4, type 12..11, IN 15.
  pipe bulk_in{0x55, 9, direction::in, transfer_type::bulk, 64, 0, speed::full};
  CHECK_EQ(tt_buffer(bulk_in), 0x9559u);
  bulk_in.dir = direction::out;
  CHECK_EQ(tt_buffer(bulk_in), 0x1559u);
  pipe ep0 = control_pipe(127, 8, speed::low);
  ep0.dir = direction::in; // a control endpoint has no direction of its own
  CHECK_EQ(tt_buffer(ep0), 0x07f0u);
  const setup_packet s = clear_tt_buffer(0x9559, 1);
  CHECK_EQ(s.request_type, 0x23u);
  CHECK_EQ(s.request, 8u);
  CHECK_EQ(s.value, 0x9559u);
  CHECK_EQ(s.index, 1u);
  CHECK_EQ(s.length, 0u);
}

TEST_CASE("usb: a transfer the controller may not run yet stays in line, and others pass it") {
  transfer_queue q;
  pipe first = control_pipe(1, 64, speed::high), second = control_pipe(2, 64, speed::high);
  transfer a, b, c;
  a.p = &first;
  b.p = &second;
  c.p = &first;
  for (transfer* each : {&a, &b, &c})
    each->on_complete = [](transfer&) noexcept {};
  q.submit(a);
  q.submit(b);
  q.submit(c);
  const auto not_first = [&](const transfer& t) { return t.p != &first; };
  CHECK(q.next(not_first) == &b);
  CHECK(!first.busy);
  CHECK(q.next(not_first) == nullptr);
  CHECK(q.next() == &a);
  q.finish(a, std::size_t{0});
  q.finish(b, std::size_t{0});
  CHECK(q.next() == &c);
  q.finish(c, std::size_t{0});
  q.deliver();
}

TEST_CASE("usb: a transfer that fails keeps its pipe until its completion has run, which can "
          "cancel what waits behind it") {
  transfer_queue q;
  pipe out{1, 2, direction::out, transfer_type::bulk, 64, 0, speed::full};
  struct node : transfer {
    io::cancel_source* cancels = nullptr;
  } a, b;
  io::cancel_source stop;
  a.p = b.p = &out;
  a.cancels = &stop;
  b.token = stop.token();
  a.on_complete = [](transfer& t) noexcept {
    CHECK(!t.p->busy);
    static_cast<node&>(t).cancels->request_cancel();
  };
  b.on_complete = [](transfer&) noexcept {};
  q.submit(a);
  q.submit(b);
  CHECK(q.next() == &a);
  q.finish(a, std::unexpected(io::error::canceled));
  CHECK(q.next() == nullptr);
  CHECK(out.busy);
  q.deliver();
  CHECK(!out.busy);
  CHECK(q.next() == nullptr);
  q.deliver();
  CHECK(b.untouched); // it never left the queue
  REQUIRE(!b.status);
  CHECK(b.status.error() == io::error::canceled);
}

TEST_CASE("usb: a waiting transfer that is canceled leaves its pipe to the one running") {
  transfer_queue q;
  pipe out{1, 2, direction::out, transfer_type::bulk, 64, 0, speed::full};
  io::cancel_source stop;
  transfer a, b;
  a.p = b.p = &out;
  b.token = stop.token();
  a.on_complete = b.on_complete = [](transfer&) noexcept {};
  q.submit(a);
  q.submit(b);
  CHECK(q.next() == &a);
  stop.request_cancel();
  CHECK(q.reap_canceled());
  q.deliver();
  CHECK(out.busy);
  q.finish(a, std::size_t{0});
  CHECK(!out.busy); // free at once: it succeeded
  q.deliver();
}

TEST_CASE("usb: a failed OUT says whether the device took none of it") {
  using usb::testing::reply;
  struct outcome {
    std::size_t packets; // taken before the fault
    reply fault;
    bool untouched;
  };
  for (const outcome& x : {outcome{0, reply::nak, true}, outcome{1, reply::nak, false},
                           outcome{0, reply::stall, true}, outcome{1, reply::stall, false},
                           outcome{0, reply::error, false}, outcome{1, reply::error, false}}) {
    bench b;
    b.hc.set_port_reset(true);
    b.hc.set_port_reset(false);
    b.fn.configuration = 2;
    b.fn.alternates[1] = 1;
    pipe out{0, 2, direction::out, transfer_type::bulk, 64, 0, speed::full};
    io::cancel_source stop;
    transfer t;
    t.p = &out;
    t.token = stop.token();
    t.buffer = b.pool.try_acquire();
    t.buffer.append(200);
    t.on_complete = [](transfer&) noexcept {};
    b.hc.submit(t);
    b.hc.poll(); // it starts
    for (std::size_t i = 0; i < x.packets; ++i)
      b.hc.poll();
    b.fn.nak_bulk_out = x.fault == reply::nak;
    b.fn.halted_out = x.fault == reply::stall;
    b.fn.error_bulk_out = x.fault == reply::error;
    b.hc.poll();
    stop.request_cancel();
    b.hc.poll();
    REQUIRE(b.hc.running() == 0u);
    REQUIRE(!t.status);
    CHECK_EQ(t.untouched, x.untouched);
  }
}

} // namespace
