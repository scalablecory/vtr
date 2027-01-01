// lan95xx: the driver over usb::testing::sim_host with the LAN95xx function model
// (sim_lan95xx.hpp), which records every request the device would not accept.
#include <cstdlib>
#include <cstring>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/lan95xx/testing/sim_lan95xx.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/enumerate.hpp>

using namespace vtr;
using lan95xx::testing::lan95xx_model;
using usb::testing::sim_host;

namespace {

using nic_t = lan95xx::device<sim_host, exec::executor, 8>;

struct fixture {
  explicit fixture(lan95xx_model::options o = {}, std::optional<io::mac_address> mac = {},
                   bool start = true)
      : fn(o), nic(hc, ex) {
    hc.attach(&fn);
    if (start)
      bring_up(mac);
  }
  ~fixture() {
    stop.request_cancel();
    settle();
    hc.shutdown();
    for (const char* v : fn.violations)
      std::fprintf(stderr, "  the driver broke a device rule: %s\n", v);
    CHECK(fn.violations.empty());
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  sim_host hc;
  lan95xx_model fn;
  fixed_buffer_pool<2048, 32> pool;
  usb::device d;
  nic_t nic;
  io::cancel_source stop;
  bool ok = false;
  io::error err{};

  // Runs `t` to its end within `limit` of virtual time and `max_spins` turns of the loop
  // (a spin, work with no timer between, fails the run).
  bool run(task<void> t, time::duration limit = time::seconds(60), int max_spins = 1'000'000) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = w.now() + limit;
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > max_spins)
        return false;
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= hc.poll();
      if (progress)
        continue;
      const time::instant dl = ex.next_timer();
      if (dl == time::instant::max() || dl > end)
        return false;
      w.wait(dl);
    }
    return true;
  }
  static task<void> up(fixture& f, std::optional<io::mac_address> mac, io::result<void>& out) {
    auto spd = co_await usb::reset_root_port(f.hc, f.ex, {});
    if (!spd) {
      out = std::unexpected(spd.error());
      co_return;
    }
    lease buf = f.pool.try_acquire();
    if (auto r = co_await usb::enumerate(f.hc, f.ex, *spd, 1, buf, f.d, {}); !r) {
      out = r;
      co_return;
    }
    if (!lan95xx::is_lan95xx(f.d.descriptor)) {
      out = std::unexpected(io::error::unsupported);
      co_return;
    }
    if (auto h = co_await usb::read_configuration(f.hc, f.ex, f.d, 0, buf, {}); !h) {
      out = std::unexpected(h.error());
      co_return;
    }
    const auto fun = lan95xx::find_function(buf.bytes());
    if (!fun) {
      out = std::unexpected(io::error::unsupported);
      co_return;
    }
    out = co_await f.nic.start(f.d, *fun, std::move(buf), {}, mac);
  }
  void bring_up(std::optional<io::mac_address> mac = {}) {
    io::result<void> r = std::unexpected(io::error::closed);
    REQUIRE(run(up(*this, mac, r)));
    ok = r.has_value();
    if (!r)
      err = r.error();
  }
  static task<void> idle(exec::executor& ex, time::duration t) { co_await ex.sleep_for(t); }
  void settle(time::duration t = time::milliseconds(20)) { (void)run(idle(ex, t)); }
  static task<void> run_nic(nic_t& n, io::cancel_token t) { co_await n.run(t); }
  void start_run() { start_detached(run_nic(nic, stop.token()), nullptr); }

  // packet contract
  using device_type = nic_t;
  static constexpr bool refuses_abandoned_receive = true;
  nic_t& device() { return nic; }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  // The adapter is unplugged: its transfers fail with not_connected from now on.
  void fail_device() { hc.detach(); }
  task<void> inject(std::span<const std::byte> f) {
    fn.to_host.emplace_back(f.begin(), f.end());
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    for (int i = 0; i < 1000 && fn.from_host.empty(); ++i)
      co_await ex.sleep_for(time::milliseconds(1));
    if (fn.from_host.empty())
      co_return 0;
    auto f = fn.from_host.front();
    fn.from_host.erase(fn.from_host.begin());
    std::memcpy(out.data(), f.data(), f.size());
    co_return f.size();
  }
  lease buffer() { return pool.try_acquire(); }

  // One receive within `limit`: its completion, or (its status the code, its lease back in
  // its pool) what it threw in `out_caught`.
  static task<void> receive_for(exec::executor& ex, nic_t& dev, lease buffer, time::duration limit,
                                io::completion<std::size_t>& out, io::testing::caught& out_caught) {
    io::cancel_source src;
    exec::executor::deadline dl(ex, src, ex.now() + limit);
    out_caught = {};
    co_await io::testing::receive_caught(dev, std::move(buffer), &out, &out_caught, src.token());
    if (out_caught.kind != io::testing::thrown::none)
      out = {std::unexpected(out_caught.code), {}};
  }
  io::completion<std::size_t> receive_now(time::duration limit = time::milliseconds(50)) {
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(receive_for(ex, nic, pool.try_acquire(), limit, out, thrown)));
    return out;
  }
  io::testing::caught thrown; // what the last receive_now or send threw
  static usb::testing::bytes frame(std::size_t n, std::uint8_t k) {
    usb::testing::bytes f(n);
    for (std::size_t i = 0; i < n; ++i)
      f[i] = static_cast<std::byte>(k + i);
    return f;
  }
  // A send: no_buffer_space as a value, or a thrown failure's code (its kind in `thrown`).
  io::result<void> send(std::size_t n, std::uint8_t k, std::uint32_t headroom = 0) {
    lease out = pool.try_acquire();
    out.clear(headroom);
    auto f = frame(n, k);
    std::memcpy(out.append(static_cast<std::uint32_t>(n)).data(), f.data(), n);
    return transmit(std::move(out));
  }
  io::result<void> transmit(lease out) {
    io::result<void> r{};
    thrown = io::testing::caught_from([&] { r = nic.try_transmit(std::move(out)); });
    if (thrown.kind != io::testing::thrown::none)
      r = std::unexpected(thrown.code);
    return r;
  }
};

} // namespace

// --- finding the function ------------------------------------------------------------------

TEST_CASE("lan95xx: the function is found by vendor and product and its three endpoints") {
  lan95xx_model m;
  const auto d = usb::parse_device_descriptor(m.device_descriptor);
  REQUIRE(d.has_value());
  CHECK(lan95xx::is_lan95xx(*d));
  auto other = *d;
  other.product = 0x9514; // the LAN9514's hub
  CHECK(!lan95xx::is_lan95xx(other));
  const auto f = lan95xx::find_function(m.configurations[0]);
  REQUIRE(f.has_value());
  CHECK_EQ(f->configuration, 1);
  CHECK_EQ(f->bulk_in.address, 0x81);
  CHECK_EQ(f->bulk_out.address, 0x02);
  CHECK_EQ(f->notify.address, 0x83);
  auto no_int = m.configurations[0];
  no_int.resize(no_int.size() - 7); // drop the interrupt endpoint
  no_int[2] = static_cast<std::byte>(no_int.size());
  no_int[13] = std::byte{2};
  CHECK(!lan95xx::find_function(no_int));
}

TEST_CASE("lan95xx: an RX status word gives the frame length without its FCS") {
  CHECK_EQ(*lan95xx::rx_frame_length(64u << 16, 64), 60);
  CHECK(!lan95xx::rx_frame_length(64u << 16 | lan95xx::bits::rx_sts_es, 64)); // error
  CHECK(!lan95xx::rx_frame_length(64u << 16, 63));                            // not held
  CHECK(!lan95xx::rx_frame_length(17u << 16, 64));                            // runt
  CHECK_EQ(*lan95xx::rx_frame_length(1518u << 16, 1518), 1514);
  CHECK(!lan95xx::rx_frame_length(1519u << 16, 1600)); // too long
}

TEST_CASE("lan95xx: duplex is the best mode both ends advertise") {
  using namespace lan95xx::phy;
  CHECK(lan95xx::full_duplex(adv_all, adv_all));
  CHECK(!lan95xx::full_duplex(adv_all, adv_csma | adv_100half | adv_10full));
  CHECK(lan95xx::full_duplex(adv_all, adv_csma | adv_10full | adv_10half));
  CHECK(!lan95xx::full_duplex(adv_all, adv_csma | adv_10half));
}

// --- bring-up ------------------------------------------------------------------------------

TEST_CASE("lan95xx: start resets the chip and the PHY and turns the MAC on") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.nic.ready());
  CHECK_EQ(f.fn.lite_resets, 1u);
  CHECK_EQ(f.fn.phy_resets, 1u);
  CHECK_EQ(f.nic.chip_id(), 0xec00u);
  const std::uint32_t hw = f.fn.reg(lan95xx::reg::hw_cfg);
  CHECK((hw & lan95xx::bits::hw_cfg_mef) == 0);
  CHECK((hw & lan95xx::bits::hw_cfg_bce) == 0);
  CHECK((hw & lan95xx::bits::hw_cfg_bir) != 0);
  const std::uint32_t cr = f.fn.reg(lan95xx::reg::mac_cr);
  CHECK((cr & lan95xx::bits::mac_cr_rxen) != 0);
  CHECK((cr & lan95xx::bits::mac_cr_txen) != 0);
  CHECK((cr & lan95xx::bits::mac_cr_mcpas) != 0);
  CHECK((cr & lan95xx::bits::mac_cr_prms) == 0);
  CHECK(f.fn.tx_on());
  CHECK_EQ(f.fn.reg(lan95xx::reg::int_ep_ctl), lan95xx::bits::int_ep_phy);
  CHECK_EQ(f.fn.phy_regs[lan95xx::phy::advertise], lan95xx::phy::adv_all);
  CHECK(f.nic.link_up());
  CHECK(f.nic.full_duplex());
  CHECK(!f.nic.link_changed()); // the state at start is not a change
  CHECK_EQ(f.nic.stats().link_changes, 0u);
  CHECK_EQ(f.nic.capabilities().mtu, 1500);
}

TEST_CASE("lan95xx: the MAC address is the EEPROM's unless one is given") {
  {
    fixture f;
    REQUIRE(f.ok);
    CHECK(f.nic.mac() == (io::mac_address{{0x02, 0x76, 0x74, 0x72, 0x95, 0x14}}));
  }
  const io::mac_address given{{0xb8, 0x27, 0xeb, 0x01, 0x02, 0x03}};
  fixture f({}, given);
  REQUIRE(f.ok);
  CHECK(f.nic.mac() == given);
  CHECK_EQ(f.fn.reg(lan95xx::reg::addrl), 0x01eb27b8u);
  CHECK_EQ(f.fn.reg(lan95xx::reg::addrh), 0x0302u);
}

TEST_CASE("lan95xx: no EEPROM address and none given fails start with invalid_argument") {
  lan95xx_model::options o;
  o.eeprom_mac = {};
  fixture f(o);
  CHECK(!f.ok);
  CHECK(f.err == io::error::invalid_argument);
  CHECK(!f.nic.ready());
  lan95xx_model::options m;
  m.eeprom_mac = {{0x01, 0, 0, 0, 0, 1}}; // multicast
  fixture g(m);
  CHECK(!g.ok);
  CHECK(g.err == io::error::invalid_argument);
}

TEST_CASE("lan95xx: an address once given is used by later starts, also after one that failed") {
  const io::mac_address given{{0xb8, 0x27, 0xeb, 0x01, 0x02, 0x03}};
  lan95xx_model::options o;
  o.eeprom_mac = {{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}}; // no EEPROM, as on a Raspberry Pi
  fixture f(o, {}, false);
  f.fn.stall_registers = true;
  f.bring_up(given);
  CHECK(!f.ok);
  f.fn.stall_registers = false;
  f.bring_up(); // as the USB supervisor starts it: without an address
  CHECK(f.ok);
  CHECK(f.nic.mac() == given);
  fixture g(o, {}, false);
  g.nic.use_address(given);
  g.bring_up();
  CHECK(g.ok);
  CHECK_EQ(g.fn.reg(lan95xx::reg::addrl), 0x01eb27b8u);
}

TEST_CASE("lan95xx: a Lite Reset that never finishes fails start with timed_out") {
  lan95xx_model::options o;
  o.lite_reset_sticks = true;
  fixture f(o);
  CHECK(!f.ok);
  CHECK(f.err == io::error::timed_out);
  CHECK_EQ(f.fn.register_reads, 1u + lan95xx::reset_polls);
}

TEST_CASE("lan95xx: an MII interface that stays busy fails start with timed_out") {
  lan95xx_model::options o;
  o.mii_sticks = true;
  fixture f(o);
  CHECK(!f.ok);
  CHECK(f.err == io::error::timed_out);
}

TEST_CASE("lan95xx: a register read of fewer than 4 bytes fails start with io_failure") {
  fixture f({}, {}, false);
  f.fn.short_reads = true;
  f.bring_up();
  CHECK(!f.ok);
  CHECK(f.err == io::error::io_failure);
}

TEST_CASE("lan95xx: a stalled register request fails start") {
  fixture f({}, {}, false);
  f.fn.stall_registers = true;
  f.bring_up();
  CHECK(!f.ok);
  CHECK(f.err == io::error::unsupported);
}

TEST_CASE("lan95xx: a link partner at half duplex clears MAC_CR's full duplex") {
  lan95xx_model::options o;
  o.partner = lan95xx::phy::adv_csma | lan95xx::phy::adv_100half;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK(f.nic.link_up());
  CHECK(!f.nic.full_duplex());
  CHECK((f.fn.reg(lan95xx::reg::mac_cr) & lan95xx::bits::mac_cr_fdpx) == 0);
}

TEST_CASE("lan95xx: no cable at start is a link down") {
  lan95xx_model::options o;
  o.cable = false;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK(!f.nic.link_up());
}

// --- packets -------------------------------------------------------------------------------

TEST_CASE("lan95xx: passes the packet contract") {
  for (const char* name : io::testing::packet_case_names) {
    fixture f;
    REQUIRE(f.ok);
    const auto r = io::testing::run_packet_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  %s: %s\n", r.suite_case, r.expr);
    CHECK(r.ok());
  }
}

TEST_CASE("lan95xx: passes the packet contract with high-speed 512-byte packets") {
  lan95xx_model::options o;
  o.bulk_packet = 512;
  for (const char* name : io::testing::packet_case_names) {
    fixture f(o);
    REQUIRE(f.ok);
    const auto r = io::testing::run_packet_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  %s: %s\n", r.suite_case, r.expr);
    CHECK(r.ok());
  }
}

TEST_CASE("lan95xx: a received frame is delivered without its status word and FCS") {
  fixture f;
  REQUIRE(f.ok);
  for (std::size_t n : {60u, 61u, 62u, 63u, 64u, 1514u}) {
    f.fn.to_host.push_back(fixture::frame(n, 7));
    auto c = f.receive_now();
    REQUIRE(c.status.has_value());
    CHECK_EQ(*c.status, n);
    REQUIRE(c.buffer.size() == n);
    CHECK(std::memcmp(c.buffer.bytes().data(), fixture::frame(n, 7).data(), n) == 0);
  }
  CHECK_EQ(f.nic.stats().rx_frames, 6u);
}

TEST_CASE("lan95xx: a frame with the error summary bit is dropped and counted") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.rx_status_errors = 1;
  f.fn.to_host.push_back(fixture::frame(100, 1));
  f.fn.to_host.push_back(fixture::frame(80, 2));
  auto c = f.receive_now();
  REQUIRE(c.status.has_value());
  CHECK_EQ(*c.status, 80u);
  CHECK_EQ(f.nic.stats().rx_bad, 1u);
}

TEST_CASE("lan95xx: runts, bad lengths and trailing bytes are counted") {
  fixture f;
  REQUIRE(f.ok);
  using usb::testing::put;
  usb::testing::bytes runt;
  put(runt, {0, 0, 22, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}); // 14 bytes: short of 22
  f.fn.raw_to_host.push_back(runt);
  usb::testing::bytes lie(40, std::byte{0});
  lie[2] = std::byte{0x00};
  lie[3] = std::byte{0x01}; // 256 bytes claimed, 36 there
  f.fn.raw_to_host.push_back(lie);
  // An 18-byte frame (22 with its FCS; 28 bytes padded) and 12 bytes of another: one short
  // packet of 40 bytes.
  usb::testing::bytes two(40, std::byte{0});
  two[2] = std::byte{22};
  f.fn.raw_to_host.push_back(two);
  auto c = f.receive_now();
  REQUIRE(c.status.has_value());
  CHECK_EQ(*c.status, 18u);
  CHECK_EQ(f.nic.stats().rx_runts, 1u);
  CHECK_EQ(f.nic.stats().rx_bad, 1u);
  CHECK_EQ(f.nic.stats().rx_trailing, 1u);
}

TEST_CASE("lan95xx: a transfer that fills the request is dropped up to its short packet") {
  fixture f;
  REQUIRE(f.ok);
  const std::uint32_t room = f.nic.receive_room();
  CHECK_EQ(room, 1600u); // 4 + 1514 + 4 + 3, in 64-byte packets, plus one
  // The fixture's leases hold 2048 bytes, so a transfer asks for 32 packets: send 64 full
  // ones (two requests filled, so the discard has to last past its second transfer), then
  // the rest of the over-long transfer: a packet that reads like a whole frame (a status
  // word for 56 bytes and its FCS: the hostile case) and the zero-length packet that ends
  // it. The rest is dropped with the first part, not delivered.
  for (std::uint32_t i = 0; i < 2 * 2048 / 64; ++i)
    f.fn.raw_to_host.push_back(usb::testing::bytes(64, std::byte{0x11}));
  usb::testing::bytes tail(64, std::byte{0x22});
  tail[0] = std::byte{0};
  tail[1] = std::byte{0};
  tail[2] = std::byte{60}; // 56 + FCS
  tail[3] = std::byte{0};
  f.fn.raw_to_host.push_back(tail);
  f.fn.raw_to_host.push_back({}); // its end
  f.fn.to_host.push_back(fixture::frame(70, 3));
  auto c = f.receive_now(time::milliseconds(200));
  REQUIRE(c.status.has_value());
  CHECK_EQ(*c.status, 70u);
  CHECK_EQ(f.nic.stats().rx_too_long, 1u);
  CHECK_EQ(f.nic.stats().rx_frames, 1u);
}

TEST_CASE("lan95xx: without the device's zero-length packet a frame is lost, none misframed") {
  lan95xx_model::options o;
  o.rx_zlp = false;
  fixture f(o);
  REQUIRE(f.ok);
  f.fn.to_host.push_back(fixture::frame(56, 1));  // 4 + 56 + 4: one whole packet, no ZLP
  f.fn.to_host.push_back(fixture::frame(100, 2)); // runs on in the same transfer: lost
  f.fn.to_host.push_back(fixture::frame(70, 3));
  auto a = f.receive_now();
  REQUIRE(a.status.has_value());
  CHECK(a.buffer.size() == 56u);
  CHECK(std::memcmp(a.buffer.bytes().data(), fixture::frame(56, 1).data(), 56) == 0);
  auto b = f.receive_now();
  REQUIRE(b.status.has_value());
  CHECK_EQ(*b.status, 70u);
  CHECK(std::memcmp(b.buffer.bytes().data(), fixture::frame(70, 3).data(), 70) == 0);
  CHECK_EQ(f.nic.stats().rx_trailing, 1u);
}

TEST_CASE("lan95xx: a lease short of receive_room is refused with invalid_argument") {
  fixture f;
  REQUIRE(f.ok);
  std::array<std::byte, 1024> small{};
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  io::testing::caught thrown;
  REQUIRE(f.run(fixture::receive_for(f.ex, f.nic, lease::borrow(small), time::milliseconds(10), out,
                                     thrown)));
  CHECK(thrown ==
        io::testing::caught{io::testing::thrown::invalid_argument, io::error::invalid_argument});
}

TEST_CASE("lan95xx: a frame goes out behind its TX command words") {
  fixture f;
  REQUIRE(f.ok);
  REQUIRE(f.send(100, 9).has_value());
  REQUIRE(f.send(100, 10, 64).has_value()); // with headroom: no move
  f.settle();
  REQUIRE(f.fn.from_host.size() == 2u);
  CHECK(f.fn.from_host[0] == fixture::frame(100, 9));
  CHECK(f.fn.from_host[1] == fixture::frame(100, 10));
  CHECK_EQ(f.nic.stats().tx_frames, 2u);
  CHECK_EQ(f.nic.tx_in_flight(), 0u);
}

TEST_CASE("lan95xx: a transfer of whole packets ends with a zero-length packet, no pad byte") {
  for (std::uint16_t mps : {std::uint16_t{64}, std::uint16_t{512}}) {
    lan95xx_model::options o;
    o.bulk_packet = mps;
    fixture f(o);
    REQUIRE(f.ok);
    const std::size_t whole = mps - 8u; // 8 + n: one whole packet
    REQUIRE(f.send(whole, 1).has_value());
    REQUIRE(f.send(whole + 1, 2).has_value());
    REQUIRE(f.send(2 * mps - 8u, 3).has_value()); // two whole packets
    f.settle();
    REQUIRE(f.fn.from_host.size() == 3u);
    CHECK(f.fn.from_host[0] == fixture::frame(whole, 1));
    CHECK(f.fn.from_host[1] == fixture::frame(whole + 1, 2));
    CHECK(f.fn.from_host[2] == fixture::frame(2 * mps - 8u, 3));
    CHECK_EQ(f.nic.stats().tx_zero_length, 2u);
    CHECK_EQ(f.fn.zero_length_ends, 2u);
    CHECK_EQ(f.nic.tx_in_flight(), 0u);
  }
}

TEST_CASE("lan95xx: a send that needs a zero-length packet needs two free slots") {
  fixture f;
  REQUIRE(f.ok);
  for (std::size_t i = 0; i + 1 < nic_t::tx_slots; ++i)
    REQUIRE(f.send(100, static_cast<std::uint8_t>(i)).has_value());
  auto r = f.send(56, 9); // one slot left, two needed
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::no_buffer_space);
  CHECK(f.send(57, 9).has_value()); // one is enough
  f.settle();
}

TEST_CASE("lan95xx: a frame with no room for its command words throws invalid_argument") {
  fixture f;
  REQUIRE(f.ok);
  const io::testing::caught refused{io::testing::thrown::invalid_argument,
                                    io::error::invalid_argument};
  const auto free_before = f.pool.available();
  std::array<std::byte, 64> mem{};
  lease cramped = lease::borrow(std::span(mem).first(60));
  cramped.append(60);
  CHECK(!f.transmit(std::move(cramped)).has_value());
  CHECK(f.thrown == refused);
  CHECK(!f.transmit(f.pool.try_acquire()).has_value()); // empty
  CHECK(f.thrown == refused);
  lease big = f.pool.try_acquire();
  big.append(1515); // untagged: one byte past the MTU and header
  CHECK(!f.transmit(std::move(big)).has_value());
  CHECK(f.thrown == refused);
  CHECK_EQ(f.pool.available(), free_before);
}

TEST_CASE("lan95xx: every slot in flight refuses a send with no_buffer_space") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.nic.has_room(nic_t::tx_slots) && !f.nic.has_room(nic_t::tx_slots + 1));
  for (std::size_t i = 0; i < nic_t::tx_slots; ++i)
    REQUIRE(f.send(100, static_cast<std::uint8_t>(i)).has_value());
  CHECK(!f.nic.has_room(1));
  auto r = f.send(100, 99);
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::no_buffer_space);
  CHECK_EQ(f.nic.stats().tx_full, 1u);
  f.settle();
  CHECK_EQ(f.fn.from_host.size(), nic_t::tx_slots);
  CHECK(f.send(100, 99).has_value()); // the slots came back
}

namespace {
// Waits (looking every 10 ms, at most `limit`) until no send is in flight.
task<void> sends_drain(exec::executor& ex, const nic_t& n, time::duration limit) {
  const time::instant end = ex.now() + limit;
  while (n.tx_in_flight() != 0 && ex.now() < end)
    co_await ex.sleep_for(time::milliseconds(10));
}
} // namespace

TEST_CASE("lan95xx: sends a device never takes time out at tx_limit and free their slots") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.nak_out = true; // every OUT packet NAKed, for good
  const auto t0 = f.w.now();
  std::size_t sent = 0;
  while (sent < 20 && f.send(100, 1).has_value())
    ++sent;
  CHECK_EQ(sent, nic_t::tx_slots);
  CHECK_EQ(f.nic.stats().tx_full, 1u);
  // Bounded in virtual time and in turns of the loop.
  REQUIRE(f.run(sends_drain(f.ex, f.nic, time::seconds(10)), time::seconds(20), 20'000));
  CHECK_EQ(f.nic.tx_in_flight(), 0u);
  CHECK_EQ(f.nic.stats().tx_timeouts, nic_t::tx_slots);
  CHECK_EQ(f.nic.stats().tx_errors, 0u);
  CHECK((f.w.now() - t0).ns >= lan95xx::transmit_limit.ns);
  CHECK((f.w.now() - t0).ns < (lan95xx::transmit_limit + time::milliseconds(100)).ns);
  CHECK(f.fn.bulk_out_naks > 0u);
  CHECK(f.fn.from_host.empty());
  CHECK_EQ(f.pool.available(), f.pool.count() - 1); // every lease back but the scratch one
  CHECK_EQ(f.hc.running(), 0u);
  CHECK(f.nic.ready()); // a timeout is not a loss
  // The slots are free again: once the device takes data, a send goes.
  f.fn.nak_out = false;
  REQUIRE(f.send(60, 2).has_value());
  f.settle();
  REQUIRE(f.fn.from_host.size() == 1u);
  CHECK(f.fn.from_host[0] == fixture::frame(60, 2));
  CHECK_EQ(f.nic.stats().tx_timeouts, nic_t::tx_slots);
}

TEST_CASE("lan95xx: a send the device takes within tx_limit is not canceled") {
  fixture f;
  REQUIRE(f.ok);
  f.nic.tx_limit = time::milliseconds(500);
  f.fn.nak_out = true;
  REQUIRE(f.send(100, 1).has_value());
  f.settle(time::milliseconds(400));
  f.fn.nak_out = false; // the device takes it before its deadline
  f.settle(time::milliseconds(400));
  CHECK_EQ(f.nic.stats().tx_timeouts, 0u);
  REQUIRE(f.fn.from_host.size() == 1u);
  CHECK(f.fn.from_host[0] == fixture::frame(100, 1));
  CHECK_EQ(f.nic.tx_in_flight(), 0u);
}

TEST_CASE("lan95xx: a timed-out send keeps its slot and lease until the host lets go of them") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.nak_out = true;
  f.hc.holds_on = true;
  REQUIRE(f.send(100, 1).has_value());
  REQUIRE(f.send(101, 2).has_value());
  REQUIRE(f.send(102, 3).has_value());
  f.settle(time::seconds(3));
  CHECK_EQ(f.nic.stats().tx_timeouts, 2u); // the two waiting for the pipe
  CHECK_EQ(f.nic.tx_in_flight(), 1u);      // the running one: the host still reads its lease
  CHECK_EQ(f.pool.available(), f.pool.count() - 2); // it and the scratch one
  f.fn.nak_out = false;                             // the device takes it at last
  f.settle();
  CHECK_EQ(f.nic.tx_in_flight(), 0u);
  CHECK_EQ(f.pool.available(), f.pool.count() - 1);
  CHECK_EQ(f.nic.stats().tx_timeouts, 2u);
  CHECK(f.nic.ready());
  f.hc.holds_on = false;
}

// --- a send that ends inside its frame ------------------------------------------------------

namespace {
task<void> detach_into(nic_t& n, io::result<void>& out) { out = co_await n.detach({}); }
task<void> start_again(fixture& f, io::result<void>& out) {
  out = co_await f.nic.start(f.d, *lan95xx::find_function(f.fn.configurations[0]),
                             f.pool.try_acquire(), {});
}
// The device was cut inside a frame and nothing more reached it: down for a supervisor to
// see, every slot and lease back; and a detach and a start alone, with no bus reset, bring
// it back to where the next frame is the next frame (the fixture checks the model's rules).
void check_cut_and_restart(fixture& f, std::size_t received) {
  CHECK(f.nic.gone());
  CHECK(!f.nic.ready());
  CHECK_EQ(f.nic.stats().tx_cut, 1u);
  CHECK_EQ(f.nic.stats().disconnects, 0u);
  CHECK(f.nic.idle());
  CHECK_EQ(f.pool.available(), f.pool.count() - 1);
  CHECK_EQ(f.fn.from_host.size(), received);
  CHECK(f.fn.violations.empty());
  CHECK(f.send(60, 9).error() == io::error::not_connected);
  f.fn.take_out_packets = -1;
  f.fn.halted_out = false;
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(detach_into(f.nic, r)));
  REQUIRE(r.has_value());
  const unsigned resets = f.fn.lite_resets;
  REQUIRE(f.run(start_again(f, r)));
  REQUIRE(r.has_value());
  CHECK_EQ(f.fn.lite_resets, resets + 1);
  CHECK(!f.nic.gone());
  REQUIRE(f.send(56, 5).has_value()); // whole packets: ends with its zero-length packet
  REQUIRE(f.send(200, 6).has_value());
  f.settle();
  REQUIRE(f.fn.from_host.size() == received + 2);
  CHECK(f.fn.from_host[received] == fixture::frame(56, 5));
  CHECK(f.fn.from_host[received + 1] == fixture::frame(200, 6));
  CHECK_EQ(f.nic.stats().tx_cut, 1u);
}
} // namespace

TEST_CASE("lan95xx: a send timed out with part of its frame taken stops the device, and what "
          "waited behind it never reaches it") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.take_out_packets = 1; // of three
  REQUIRE(f.send(180, 1).has_value());
  f.settle(time::milliseconds(500));
  REQUIRE(f.send(60, 2).has_value()); // its own deadline is half a second later
  f.settle(time::milliseconds(1450));
  CHECK(f.nic.ready());
  const std::uint64_t started = f.hc.started;
  f.settle(time::milliseconds(100)); // the first gives up
  CHECK_EQ(f.hc.started, started);
  CHECK_EQ(f.nic.stats().tx_timeouts, 1u);
  check_cut_and_restart(f, 0);
}

TEST_CASE("lan95xx: a send that stalls or fails inside its frame stops the device") {
  for (const auto how : {usb::testing::reply::stall, usb::testing::reply::error}) {
    fixture f;
    REQUIRE(f.ok);
    f.fn.take_out_packets = 1;
    f.fn.then_out = how;
    REQUIRE(f.send(180, 1).has_value());
    f.settle();
    CHECK_EQ(f.nic.stats().tx_errors, 1u);
    CHECK_EQ(f.fn.halts_cleared, 0u);
    check_cut_and_restart(f, 0);
  }
}

TEST_CASE("lan95xx: a first packet that fails on the bus may have arrived: the device stops") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.take_out_packets = 0;
  f.fn.then_out = usb::testing::reply::error;
  REQUIRE(f.send(60, 1).has_value());
  f.settle();
  CHECK_EQ(f.nic.stats().tx_errors, 1u);
  check_cut_and_restart(f, 0);
}

TEST_CASE("lan95xx: a whole-packet frame whose zero-length packet times out stops the device") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.take_out_packets = 1;
  REQUIRE(f.send(56, 1).has_value()); // 64 bytes with its command words
  f.settle(time::milliseconds(2100));
  CHECK_EQ(f.nic.stats().tx_timeouts, 1u);
  check_cut_and_restart(f, 0);
}

TEST_CASE("lan95xx: a whole-packet frame taken after its zero-length packet timed out stops the "
          "device") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.nak_out = true;
  f.hc.holds_on = true; // the frame goes on past its deadline; what waits behind it does not
  REQUIRE(f.send(56, 1).has_value());
  f.settle(time::milliseconds(2100));
  CHECK_EQ(f.nic.stats().tx_timeouts, 1u);
  CHECK(f.nic.ready());
  f.fn.nak_out = false;
  f.settle();
  f.hc.holds_on = false;
  check_cut_and_restart(f, 0);
}

TEST_CASE("lan95xx: a whole-packet frame refused at its start takes its zero-length packet with "
          "it") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.halted_out = true;
  REQUIRE(f.send(56, 1).has_value());
  f.settle();
  CHECK_EQ(f.fn.zero_length_ends, 0u);
  CHECK_EQ(f.fn.halts_cleared, 1u);
  CHECK_EQ(f.nic.stats().tx_errors, 1u);
  CHECK_EQ(f.nic.stats().tx_timeouts, 0u);
  CHECK_EQ(f.nic.stats().tx_cut, 0u);
  CHECK(f.nic.ready());
  REQUIRE(f.send(56, 2).has_value());
  f.settle();
  REQUIRE(f.fn.from_host.size() == 1u);
  CHECK(f.fn.from_host[0] == fixture::frame(56, 2));
}

TEST_CASE("lan95xx: a send canceled by stop is not a timeout") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.nak_out = true;
  REQUIRE(f.send(100, 1).has_value());
  f.settle();
  f.nic.stop();
  f.settle();
  CHECK(f.nic.idle());
  CHECK_EQ(f.nic.stats().tx_timeouts, 0u);
  CHECK_EQ(f.nic.stats().tx_errors, 0u);
  CHECK_EQ(f.pool.available(), f.pool.count() - 1); // the scratch lease, kept
}

TEST_CASE("lan95xx: before the first start it is not connected, so that a receive loop waits") {
  fixture f({}, {}, false);
  const io::testing::caught absent{io::testing::thrown::io_failure, io::error::not_connected};
  CHECK(!f.send(60, 1).has_value());
  CHECK(f.thrown == absent);
  (void)f.receive_now();
  CHECK(f.thrown == absent);
  CHECK_EQ(f.pool.available(), f.pool.count());
}

TEST_CASE("lan95xx: a stop before the first start closes it") {
  fixture f({}, {}, false);
  f.nic.stop();
  const io::testing::caught closed{io::testing::thrown::state_conflict, io::error::closed};
  CHECK(!f.send(60, 1).has_value());
  CHECK(f.thrown == closed);
  (void)f.receive_now();
  CHECK(f.thrown == closed);
}

TEST_CASE("lan95xx: a receive canceled inside a frame does not leave its rest as the next frame") {
  fixture f;
  REQUIRE(f.ok);
  usb::testing::bytes first(300);
  first[126] = std::byte{0x40}; // reads as a status word at the start of the third packet
  f.fn.to_host.push_back(first);
  io::cancel_source cancel;
  io::completion<std::size_t> cut{std::unexpected(io::error::closed), {}};
  io::testing::caught thrown{};
  start_detached(
      io::testing::receive_caught(f.nic, f.pool.try_acquire(), &cut, &thrown, cancel.token()),
      nullptr);
  const std::uint64_t before = f.hc.packets;
  for (int i = 0; i < 10 && f.hc.packets < before + 2; ++i)
    (void)f.hc.poll();
  REQUIRE(f.hc.packets == before + 2); // two packets of five
  cancel.request_cancel();
  f.settle();
  CHECK(!cut.status && cut.status.error() == io::error::canceled);
  f.fn.to_host.push_back(fixture::frame(100, 9));
  const auto next = f.receive_now();
  REQUIRE(next.status.has_value());
  CHECK_EQ(*next.status, 100u);
  CHECK(next.buffer.bytes()[0] == std::byte{9});
  CHECK_EQ(f.nic.stats().rx_frames, 1u);
}

TEST_CASE("lan95xx: destroying a coroutine panics while its receive runs, not before or after") {
  enum class given_up { unstarted, running, canceled };
  for (const given_up when : {given_up::unstarted, given_up::running, given_up::canceled}) {
    fixture f;
    REQUIRE(f.ok);
    io::cancel_source stop;
    io::completion<std::size_t> out{};
    io::testing::caught thrown;
    const auto [aborted, text] = vtr::testing::panics_with([&] {
      auto waiting =
          io::testing::receive_caught(f.nic, f.pool.try_acquire(), &out, &thrown, stop.token());
      if (when != given_up::unstarted) {
        waiting.handle().resume();
        f.hc.poll();
      }
      if (when == given_up::canceled) {
        stop.request_cancel();
        f.hc.poll();
        if (!waiting.done())
          std::abort(); // the child's: read as a panic, which is not expected here
      }
      waiting = {};
    });
    CHECK_EQ(aborted, when == given_up::running);
    CHECK_EQ(text.contains("usb: a coroutine was destroyed while its transfer ran"), aborted);
  }
}

TEST_CASE("lan95xx: destroying the device panics while its receive runs") {
  fixture f;
  REQUIRE(f.ok);
  io::completion<std::size_t> out{};
  io::testing::caught thrown;
  const auto [aborted, text] = vtr::testing::panics_with([&] {
    auto waiting = io::testing::receive_caught(f.nic, f.pool.try_acquire(), &out, &thrown);
    waiting.handle().resume();
    std::destroy_at(&f.nic);
    std::_Exit(0);
  });
  CHECK(aborted);
  CHECK(text.contains("lan95xx: a device was destroyed while a transfer ran"));
}

// --- link ----------------------------------------------------------------------------------

TEST_CASE("lan95xx: a link that drops and returns between reads ends up (BMSR latches low)") {
  fixture f;
  REQUIRE(f.ok);
  f.nic.notify_period = time::milliseconds(10);
  f.start_run();
  f.settle(time::milliseconds(50));
  f.fn.set_cable(false); // down and up again before the driver looks
  f.fn.set_cable(true);
  f.settle(time::milliseconds(50));
  CHECK(f.nic.link_up());
  CHECK(!f.nic.link_changed());
}

TEST_CASE("lan95xx: a cable pulled and plugged back is reported through the PHY interrupt") {
  fixture f;
  REQUIRE(f.ok);
  f.nic.notify_period = time::milliseconds(10);
  f.start_run();
  f.settle(time::milliseconds(50));
  CHECK(!f.nic.link_changed());
  f.fn.set_cable(false);
  f.settle(time::milliseconds(50));
  CHECK(!f.nic.link_up());
  CHECK(f.nic.link_changed() == std::optional<bool>(false));
  f.fn.set_cable(true);
  f.settle(time::milliseconds(50));
  CHECK(f.nic.link_up());
  CHECK(f.nic.link_changed() == std::optional<bool>(true));
  CHECK_EQ(f.nic.stats().link_changes, 2u);
  CHECK(f.fn.int_reports >= 2u);
  CHECK_EQ(f.fn.reg(lan95xx::reg::int_sts) & lan95xx::bits::int_sts_phy, 0u); // cleared
}

TEST_CASE("lan95xx: a run that begins before the first start follows the link once it is up") {
  fixture f({}, {}, false);
  f.start_run();
  f.settle(time::milliseconds(300));
  f.bring_up();
  REQUIRE(f.ok);
  f.settle(time::milliseconds(300));
  f.fn.set_cable(false);
  f.settle(time::milliseconds(300));
  CHECK(!f.nic.link_up());
}

TEST_CASE("lan95xx: a failing interrupt endpoint is not a spin") {
  fixture f;
  REQUIRE(f.ok);
  f.start_run();
  f.fn.halted_notify = true;    // the endpoint stalls every poll
  f.fn.stall_everything = true; // and its clear is refused
  f.settle(time::seconds(1));
  // One read per notify_period (100 ms): about ten, not thousands.
  CHECK(f.nic.stats().notify_errors >= 8u);
  CHECK(f.nic.stats().notify_errors <= 12u);
  f.fn.stall_everything = false;
  f.fn.halted_notify = false;
}

TEST_CASE("lan95xx: a register request failing after a PHY interrupt is counted") {
  fixture f;
  REQUIRE(f.ok);
  f.nic.notify_period = time::milliseconds(10);
  f.start_run();
  f.settle(time::milliseconds(50));
  f.fn.stall_registers = true;
  f.fn.set_cable(false);
  f.settle(time::milliseconds(50));
  CHECK(f.nic.stats().register_errors >= 1u);
  f.fn.stall_registers = false;
  f.settle(time::milliseconds(50));
  CHECK(!f.nic.link_up()); // the next report is acted on
}

// --- halts, stop, disconnect, endpoint sizes (review 2026-12-12: P13BS-10, 11, 12) ---------

TEST_CASE("lan95xx: a halted bulk IN is cleared within the receive") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.halted_in = true;
  f.fn.to_host.push_back(fixture::frame(60, 5));
  auto c = f.receive_now();
  REQUIRE(c.status.has_value());
  CHECK_EQ(*c.status, 60u);
  CHECK_EQ(f.fn.halts_cleared, 1u);
  CHECK_EQ(f.nic.stats().halts, 1u);
  // A halt whose clear is refused (the control request stalls too) fails the receive with
  // the clear's error, the device's io_failure: no loop.
  f.fn.halted_in = true;
  f.fn.stall_everything = true;
  c = f.receive_now();
  CHECK(f.thrown == io::testing::caught{io::testing::thrown::io_failure, io::error::unsupported});
  CHECK_EQ(f.fn.halts_cleared, 1u);
  f.fn.stall_everything = false;
  f.fn.halted_in = false;
}

TEST_CASE("lan95xx: a halted bulk OUT is cleared; the next send goes out") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.halted_out = true;
  REQUIRE(f.send(60, 1).has_value()); // stalls: lost, and the halt is cleared
  f.settle();
  CHECK_EQ(f.fn.halts_cleared, 1u);
  CHECK_EQ(f.nic.stats().halts, 1u);
  CHECK_EQ(f.nic.stats().tx_errors, 1u);
  REQUIRE(f.send(70, 2).has_value());
  f.settle();
  REQUIRE(f.fn.from_host.size() == 1u);
  CHECK(f.fn.from_host[0] == fixture::frame(70, 2));
}

TEST_CASE("lan95xx: a halted interrupt endpoint is cleared and the link still followed") {
  fixture f;
  REQUIRE(f.ok);
  f.nic.notify_period = time::milliseconds(10);
  f.fn.halted_notify = true;
  f.start_run();
  f.settle(time::milliseconds(50));
  CHECK_EQ(f.fn.halts_cleared, 1u);
  CHECK_EQ(f.nic.stats().halts, 1u);
  f.fn.set_cable(false);
  f.settle(time::milliseconds(50));
  CHECK(!f.nic.link_up());
}

TEST_CASE("lan95xx: stop cancels sends and receives; idle, then start again") {
  fixture f;
  REQUIRE(f.ok);
  f.hc.hang = true; // nothing completes by itself
  REQUIRE(f.send(100, 1).has_value());
  REQUIRE(f.send(56, 2).has_value()); // and its zero-length packet
  io::completion<std::size_t> rx{std::unexpected(io::error::timed_out), {}};
  struct recv {
    static task<void> run(nic_t& n, lease l, io::completion<std::size_t>& out) {
      out = co_await n.receive(std::move(l)); // no token of its own
    }
  };
  start_detached(recv::run(f.nic, f.pool.try_acquire(), rx), nullptr);
  f.settle();
  CHECK(!f.nic.idle());
  CHECK_EQ(f.nic.tx_in_flight(), 3u);
  f.nic.stop();
  CHECK(!f.nic.ready());
  CHECK(f.send(60, 3).error() == io::error::closed);
  {
    // Not idle yet (the host has not completed the canceled transfers): start() refuses.
    struct restart {
      static task<void> run(fixture& f, io::result<void>& out) {
        out = co_await f.nic.start(f.d, *lan95xx::find_function(f.fn.configurations[0]),
                                   f.pool.try_acquire(), {});
      }
    };
    io::result<void> early = {};
    REQUIRE(f.run(restart::run(f, early)));
    REQUIRE(!early.has_value());
    CHECK(early.error() == io::error::invalid_argument);
  }
  f.settle();
  CHECK(f.nic.idle());
  CHECK_EQ(f.nic.tx_in_flight(), 0u);
  REQUIRE(!rx.status.has_value());
  CHECK(rx.status.error() == io::error::canceled);
  CHECK(!rx.buffer.empty()); // the lease came back
  CHECK(f.fn.from_host.empty());
  f.hc.hang = false;
  // A receive after stop is refused at once.
  auto late = f.receive_now();
  CHECK(!late.status && late.status.error() == io::error::closed);
  // And the device comes up again.
  f.bring_up();
  REQUIRE(f.ok);
  REQUIRE(f.send(80, 4).has_value());
  f.settle();
  REQUIRE(f.fn.from_host.size() == 1u);
  CHECK(f.fn.from_host[0] == fixture::frame(80, 4));
}

TEST_CASE("lan95xx: a device gone from the bus stops the driver") {
  fixture f;
  REQUIRE(f.ok);
  f.start_run();
  f.hc.detach();
  const io::testing::caught lost{io::testing::thrown::io_failure, io::error::not_connected};
  (void)f.receive_now();
  CHECK(f.thrown == lost);
  CHECK(f.nic.disconnected());
  CHECK(!f.nic.ready());
  CHECK_EQ(f.nic.stats().disconnects, 1u);
  CHECK(!f.send(60, 1).has_value());
  CHECK(f.thrown == lost);
  (void)f.receive_now();
  CHECK(f.thrown == lost);
  f.settle(time::milliseconds(300));
  CHECK(f.nic.idle());
  f.hc.attach(&f.fn); // for the fixture's teardown
}

// --- recovery after a USB loss, a reader whose reads fail (P13B-C1) -------------------------

namespace {
task<void> receive_loop(fixture& f, std::uint64_t& frames, std::uint64_t& not_connected,
                        std::uint64_t& ended) {
  const io::cancel_token stop = f.stop.token();
  while (!stop.requested()) {
    io::completion<std::size_t> c{std::unexpected(io::error::io_failure), {}};
    io::testing::caught thrown; // net::receive_loop's rule: a thrown failure is its code
    co_await io::testing::receive_caught(f.nic, f.pool.try_acquire(), &c, &thrown, stop);
    if (thrown.kind != io::testing::thrown::none)
      c.status = std::unexpected(thrown.code);
    if (c.status) {
      ++frames;
      continue;
    }
    if (c.status.error() == io::error::canceled || c.status.error() == io::error::closed) {
      ++ended; // net::receive_loop would end here
      co_return;
    }
    if (c.status.error() == io::error::not_connected)
      ++not_connected;
    co_await f.ex.sleep_for(time::milliseconds(20), stop);
  }
}
} // namespace

TEST_CASE("lan95xx: a device gone and detached comes back with its address; the link goes down "
          "and up and a receive loop carries on") {
  const io::mac_address given{{0xb8, 0x27, 0xeb, 0x01, 0x02, 0x03}};
  // Before the fixture: its teardown ends the loop, which counts into them.
  std::uint64_t frames = 0, not_connected = 0, ended = 0;
  fixture f({}, given);
  REQUIRE(f.ok);
  f.start_run();
  start_detached(receive_loop(f, frames, not_connected, ended), nullptr);
  f.fn.to_host.push_back(fixture::frame(60, 1));
  f.settle(time::milliseconds(50));
  CHECK_EQ(frames, 1u);
  // Off the bus: the receive in flight finds it gone.
  f.hc.detach();
  f.settle(time::milliseconds(100));
  CHECK(f.nic.gone());
  CHECK(!f.nic.ready());
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(detach_into(f.nic, r)));
  CHECK(r.has_value());
  CHECK(f.nic.idle());
  CHECK_EQ(f.nic.stats().detaches, 1u);
  CHECK(f.nic.link_changed() == std::optional<bool>(false));
  CHECK(not_connected >= 1u);
  CHECK_EQ(ended, 0u); // not_connected, never closed or canceled: the loop retries
  // Back on the bus, enumerated again, started without an address: the one it had.
  f.hc.attach(&f.fn);
  f.bring_up();
  REQUIRE(f.ok);
  CHECK(f.nic.mac() == given);
  CHECK_EQ(f.fn.reg(lan95xx::reg::addrl), 0x01eb27b8u);
  CHECK(f.nic.link_changed() == std::optional<bool>(true));
  f.fn.to_host.push_back(fixture::frame(70, 2));
  f.settle(time::milliseconds(100));
  CHECK_EQ(frames, 2u);
  CHECK_EQ(ended, 0u);
  // run() went on across the loss: the PHY interrupt is followed again.
  f.nic.notify_period = time::milliseconds(10);
  f.settle(time::milliseconds(150));
  f.fn.set_cable(false);
  f.settle(time::milliseconds(50));
  CHECK(f.nic.link_changed() == std::optional<bool>(false));
}

TEST_CASE("lan95xx: detach cancels the notification read and returns once all completed") {
  fixture f;
  REQUIRE(f.ok);
  f.start_run();
  f.settle(time::milliseconds(150));
  f.hc.hang = true; // nothing completes by itself
  f.settle(time::milliseconds(150));
  CHECK_EQ(f.nic.tx_in_flight(), 0u);
  CHECK(!f.nic.idle()); // the notification read is in flight
  REQUIRE(f.send(100, 1).has_value());
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(detach_into(f.nic, r)));
  CHECK(r.has_value());
  CHECK(f.nic.idle());
  CHECK_EQ(f.hc.running(), 0u);
  CHECK_EQ(f.pool.available(), f.pool.count() - 1); // the scratch lease, kept
  const io::testing::caught lost{io::testing::thrown::io_failure, io::error::not_connected};
  CHECK(!f.send(60, 2).has_value());
  CHECK(f.thrown == lost);
  (void)f.receive_now();
  CHECK(f.thrown == lost);
  f.hc.hang = false;
}

TEST_CASE("lan95xx: a notification read that fails at once is retried a period later") {
  // The read loop's wait is the only thing pacing it when every read fails (P13B-C1:
  // it once spun while the executor's timer heap was full; arming cannot fail now,
  // decision 0093).
  fixture f;
  REQUIRE(f.ok);
  // Every read fails at once (the endpoint halted, its clear refused).
  f.fn.halted_notify = true;
  f.fn.stall_everything = true;
  f.start_run();
  f.settle(time::milliseconds(150));
  const auto errors1 = f.nic.stats().notify_errors;
  f.settle(time::seconds(1)); // a read every period
  CHECK(f.nic.stats().notify_errors >= errors1 + 8);
  CHECK(f.nic.stats().notify_errors <= errors1 + 12);
  f.fn.stall_everything = false;
  f.fn.halted_notify = false;
}

TEST_CASE("lan95xx: an interrupt endpoint outside 4 to 64 bytes is not taken") {
  for (const int sz : {0, 2, 65, 512}) {
    const auto n = static_cast<std::uint16_t>(sz);
    lan95xx_model::options o;
    o.notify_packet = n;
    lan95xx_model m(o);
    CHECK(!lan95xx::find_function(m.configurations[0]));
  }
  lan95xx_model::options ok;
  ok.notify_packet = 64;
  lan95xx_model m(ok);
  const auto fun = lan95xx::find_function(m.configurations[0]);
  REQUIRE(fun.has_value());
  // start() refuses one built by hand.
  fixture f({}, {}, false);
  auto bad = *fun;
  bad.notify.max_packet = 512;
  struct up_bad {
    static task<void> run(fixture& f, lan95xx::function fn, io::result<void>& out) {
      out = co_await f.nic.start(f.d, fn, f.pool.try_acquire(), {});
    }
  };
  io::result<void> out = std::unexpected(io::error::closed);
  REQUIRE(f.run(up_bad::run(f, bad, out)));
  REQUIRE(!out.has_value());
  CHECK(out.error() == io::error::invalid_argument);
}
