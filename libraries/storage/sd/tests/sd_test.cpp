// sd: the card driver over the simulated host and card (testing/sim_card.hpp): register
// parsing, initialization of SDHC, SDSC version 2 and version 1 cards, the block contract,
// addressing, multi-block transfers and their STOP_TRANSMISSION, and each failure the
// phase names (command timeout, bad response, CRC, card removed) plus a host that never
// completes, a card that stays busy, write protection and a second request while one runs.
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <vector>

using namespace vtr;
using sd::testing::sim_card;
using sd::testing::sim_host;

namespace {

constexpr std::uint32_t buf_size = 32768;
constexpr std::uint32_t buf_count = 8;
struct aligned_pool {
  alignas(4096) std::byte memory[buffer_pool::memory_required(buf_size, buf_count)];
  buffer_pool pool{memory, buf_size, buf_count};
};

using card_t = sd::card<sim_host, exec::executor>;

// The card throws its failures (decision 0096): the helpers below return a thrown
// failure's code as the status, with an empty buffer, and record its kind here
// (thrown::none: nothing thrown).
using io::testing::thrown;
thrown last_thrown = thrown::none;
template <class Op>
task<void> settle(Op op, io::completion<std::size_t>& out) {
  last_thrown = thrown::none;
  try {
    out = co_await std::move(op);
  } catch (const vtr::failure& e) {
    out = {std::unexpected(e.code()), {}};
    last_thrown = io::testing::kind_of(e);
  }
}

struct fixture {
  explicit fixture(sd::testing::card_options o = {}, bool start = true)
      : sc(o), host(sc), card(host, ex) {
    if (start)
      up = init().has_value();
  }
  ~fixture() {
    for (const char* v : sc.violations)
      std::fprintf(stderr, "  the driver broke a card rule: %s\n", v);
    CHECK(sc.violations.empty() || expect_violations);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  sim_card sc;
  sim_host host;
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  card_t card;
  aligned_pool buffers;
  bool up = false;
  bool expect_violations = false;

  using device_type = card_t;
  card_t& device() { return card; }
  lease buffer() { return buffers.pool.try_acquire(); }
  std::size_t buffers_free() { return buffers.pool.available(); }
  void lose_unflushed() {}                     // nothing is volatile: what completed is on the card
  void fail_device() { host.present = false; } // every request: not_connected

  bool run(task<void> t, time::duration limit = time::seconds(60)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = w.now() + limit;
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 2'000'000)
        return false;
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= host.poll();
      if (progress)
        continue;
      const time::instant d = ex.next_timer();
      if (d == time::instant::max() || d > end)
        return false;
      w.wait(d);
    }
    return true;
  }

  static task<void> init_into(card_t& c, io::result<void>& out) { out = co_await c.init({}); }
  io::result<void> init() {
    io::result<void> out = std::unexpected(io::error::closed);
    REQUIRE(run(init_into(card, out)));
    return out;
  }
  static task<void> read_into(card_t& c, std::uint64_t lba, std::uint32_t n, lease l,
                              io::cancel_token t, io::completion<std::size_t>& out) {
    co_await settle(c.read_blocks(lba, n, std::move(l), t), out);
  }
  io::completion<std::size_t> read(std::uint64_t lba, std::uint32_t n = 1) {
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(read_into(card, lba, n, buffer(), {}, out)));
    return out;
  }
  static task<void> write_into(card_t& c, std::uint64_t lba, lease l,
                               io::completion<std::size_t>& out) {
    co_await settle(c.write_blocks(lba, std::move(l)), out);
  }
  io::completion<std::size_t> write(std::uint64_t lba, std::uint32_t n, std::uint8_t v) {
    lease l = buffer();
    std::memset(l.append(n * 512).data(), v, n * 512);
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(write_into(card, lba, std::move(l), out)));
    return out;
  }
  void fill(std::uint64_t lba, std::uint8_t v) { std::memset(sc.block(lba).data(), v, 512); }
  std::size_t count(std::uint8_t cmd) const {
    return static_cast<std::size_t>(std::count(sc.log.begin(), sc.log.end(), cmd));
  }
};

void contract_case(const char* name, sd::testing::card_options o = {}) {
  fixture f(o);
  REQUIRE(f.up);
  const auto r = io::testing::run_block_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}

} // namespace

// --- registers ---------------------------------------------------------------------------

TEST_CASE("sd: CSD version 2.0 gives the capacity from C_SIZE, and TRAN_SPEED the clock") {
  std::array<std::uint32_t, 4> r{};
  // structure 1, TRAN_SPEED 0x32 (25 MHz), C_SIZE 0x3b37 (about 7.4 GiB).
  r[3] = (1u << 30) | 0x32;
  r[1] = 0x3b37u << 16;
  const auto c = sd::parse_csd(r);
  REQUIRE(c.has_value());
  CHECK_EQ(c->structure, 1u);
  CHECK_EQ(c->capacity, (0x3b37ull + 1) * 512 * 1024);
  CHECK_EQ(c->max_speed_hz, 25'000'000u);
  r[3] = (1u << 30) | 0x5a; // 50 MHz
  CHECK_EQ(sd::parse_csd(r)->max_speed_hz, 50'000'000u);
}

TEST_CASE("sd: CSD version 1.0 gives (C_SIZE + 1) << (C_SIZE_MULT + 2 + READ_BL_LEN)") {
  std::array<std::uint32_t, 4> s{}; // structure 0; fields by the register table's numbering
  auto put = [&](unsigned hi, unsigned lo, std::uint32_t v) {
    for (unsigned b = lo; b <= hi; ++b)
      s[b / 32] |= ((v >> (b - lo)) & 1u) << (b % 32);
  };
  put(103, 96, 0x32);
  put(83, 80, 10);
  put(73, 62, 0xfff);
  put(49, 47, 7);
  const auto c = sd::parse_csd(s);
  REQUIRE(c.has_value());
  CHECK_EQ(c->structure, 0u);
  CHECK_EQ(c->capacity, 4096ull << (7 + 2 + 10)); // 2 GiB, the SDSC maximum
}

TEST_CASE("sd: a CSD of an unknown structure or speed does not parse") {
  std::array<std::uint32_t, 4> r{};
  r[3] = (3u << 30) | 0x32; // SDUC
  CHECK(!sd::parse_csd(r).has_value());
  r[3] = (1u << 30) | 0x04; // rate unit 4: reserved
  CHECK(!sd::parse_csd(r).has_value());
  r[3] = (1u << 30) | 0x02; // factor 0: reserved
  CHECK(!sd::parse_csd(r).has_value());
  std::array<std::uint32_t, 4> v1{};
  v1[3] = 0x32;
  v1[2] = 8u << 16; // READ_BL_LEN 8: not allowed
  CHECK(!sd::parse_csd(v1).has_value());
}

TEST_CASE("sd: the CID gives the manufacturer, OEM, product name and serial number") {
  fixture f;
  REQUIRE(f.up);
  const auto id = sd::parse_cid(f.card.info().cid);
  CHECK_EQ(id.manufacturer, 2u);
  CHECK(id.oem[0] == 'V' && id.oem[1] == 'T');
  CHECK(std::string_view(id.product, 5) == "SDSIM");
  CHECK_EQ(id.serial, 0x12345678u);
}

// --- initialization ----------------------------------------------------------------------

TEST_CASE("sd: an SDHC card is identified, selected, set to 4 bits and clocked at 25 MHz") {
  fixture f;
  REQUIRE(f.up);
  const auto& i = f.card.info();
  CHECK(i.version2);
  CHECK(i.high_capacity);
  CHECK_EQ(i.rca, 0x4567u);
  CHECK_EQ(i.blocks, 4096u);
  CHECK_EQ(i.bus_width, 4u);
  CHECK_EQ(f.host.width, 4u);
  CHECK_EQ(f.sc.bus_width(), 4u);
  CHECK_EQ(i.clock_hz, 25'000'000u);
  CHECK(f.sc.state() == sd::card_state::tran);
  // The sequence: CMD0, CMD8, (CMD55 ACMD41) until ready, CMD2, CMD3, CMD9, CMD7, CMD55
  // ACMD6; no CMD16 on a block-addressed card.
  const std::vector<std::uint8_t> want{0,  8,   55, 141, 55, 141, 55, 141,
                                       55, 141, 2,  3,   9,  7,   55, 106};
  CHECK(f.sc.log == want);
  const auto g = f.card.geometry();
  CHECK(io::valid_geometry(g));
  CHECK_EQ(g.block_count, 4096u);
  CHECK(!g.volatile_cache);
}

TEST_CASE("sd: identification runs at 400 kHz, data transfer at the card's speed") {
  sd::testing::card_options o;
  o.tran_speed = 0x2a; // 20 MHz: below the default-speed clock
  fixture f(o, false);
  f.host.max_clock = 50'000'000;
  REQUIRE(f.init().has_value());
  CHECK_EQ(f.card.info().clock_hz, 20'000'000u);
  CHECK_EQ(f.host.clock_sets, 2u);
}

TEST_CASE("sd: a version 2 SDSC card is byte addressed after SET_BLOCKLEN") {
  sd::testing::card_options o;
  o.high_capacity = false;
  fixture f(o);
  REQUIRE(f.up);
  CHECK(f.card.info().version2);
  CHECK(!f.card.info().high_capacity);
  CHECK_EQ(f.card.info().blocks, 4096u);
  CHECK_EQ(f.count(16), 1u);
  f.fill(3, 0x33);
  auto c = f.read(3);
  REQUIRE(c.status.has_value());
  CHECK(c.buffer.bytes()[0] == std::byte{0x33} && c.buffer.bytes()[511] == std::byte{0x33});
}

TEST_CASE("sd: a version 1 card (no answer to CMD8) is initialized without HCS") {
  sd::testing::card_options o;
  o.high_capacity = false;
  o.version2 = false;
  fixture f(o);
  REQUIRE(f.up);
  CHECK(!f.card.info().version2);
  CHECK(!f.card.info().high_capacity);
  f.fill(7, 0x77);
  auto c = f.read(7);
  REQUIRE(c.status.has_value());
  CHECK(c.buffer.bytes()[100] == std::byte{0x77});
}

TEST_CASE("sd: a relative address of 0 is asked for again") {
  sd::testing::card_options o;
  o.zero_rca_answers = 1;
  fixture f(o);
  REQUIRE(f.up);
  CHECK_EQ(f.card.info().rca, 0x4567u);
  CHECK_EQ(f.count(3), 2u);
}

TEST_CASE("sd: a card that never finishes power-up fails init with timed_out after 1 s") {
  fixture f({}, false);
  f.sc.never_powered_up = true;
  const time::instant start = f.w.now();
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::timed_out);
  CHECK(f.w.now() - start >= sd::power_up_limit);
  CHECK(f.w.now() - start < sd::power_up_limit + time::milliseconds(100));
  CHECK(!f.card.ready());
}

TEST_CASE("sd: a wrong CMD8 echo is refused as unsupported") {
  fixture f({}, false);
  f.sc.answer_cmd8_wrongly = true;
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::unsupported);
}

TEST_CASE("sd: no card in the slot fails init with not_connected") {
  fixture f({}, false);
  f.host.present = false;
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::not_connected);
  CHECK_EQ(f.sc.commands, 0u);
}

TEST_CASE("sd: a card that answers nothing fails init with timed_out (command timeout)") {
  fixture f({}, false);
  f.sc.no_answer = {sd::cmd::app_cmd}; // a version 2 card that then goes silent
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::timed_out);
  CHECK(f.card.stats().command_timeouts >= 1u);
}

TEST_CASE("sd: a card silent to CMD8 and ACMD41 is not an SD card: unsupported") {
  fixture f({}, false);
  f.sc.no_answer = {sd::cmd::send_if_cond, sd::cmd::app_cmd}; // an MMC card answers neither
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::unsupported);
  CHECK(f.card.stats().command_timeouts >= 2u);
}

TEST_CASE("sd: a response CRC error during init fails it with io_failure") {
  fixture f({}, false);
  f.sc.response_crc_errors = 1; // the first response: CMD0 has none, so CMD8's
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::io_failure);
  CHECK(f.card.stats().transfer_errors >= 1u);
}

TEST_CASE("sd: requests before init throw state_conflict (closed), the lease back in its pool") {
  fixture f({}, false);
  auto c = f.read(0);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::closed);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK_EQ(f.buffers_free(), buf_count);
  CHECK_EQ(f.sc.commands, 0u);
}

// --- the block contract ------------------------------------------------------------------

TEST_CASE("sd: SDHC passes the block contract") {
  for (const char* name : io::testing::block_case_names)
    contract_case(name);
}

TEST_CASE("sd: SDSC passes the block contract") {
  sd::testing::card_options o;
  o.high_capacity = false;
  for (const char* name : io::testing::block_case_names)
    contract_case(name, o);
}

// --- transfers ---------------------------------------------------------------------------

TEST_CASE("sd: block reads land at their LBA, single and multi-block") {
  fixture f;
  REQUIRE(f.up);
  for (std::uint64_t b = 0; b < 8; ++b)
    f.fill(100 + b, static_cast<std::uint8_t>(0x10 + b));
  auto one = f.read(103);
  REQUIRE(one.status.has_value());
  CHECK(one.buffer.bytes()[0] == std::byte{0x13});
  CHECK_EQ(f.count(17), 1u);
  CHECK_EQ(f.count(12), 0u); // a single-block read ends by itself
  auto many = f.read(100, 8);
  REQUIRE(many.status.has_value());
  CHECK_EQ(*many.status, 8u * 512);
  for (unsigned b = 0; b < 8; ++b)
    CHECK(many.buffer.bytes()[b * 512 + 7] == std::byte{static_cast<std::uint8_t>(0x10 + b)});
  CHECK_EQ(f.count(18), 1u);
  CHECK_EQ(f.count(12), 1u); // CMD18 is ended by CMD12
  CHECK_EQ(f.card.stats().blocks_read, 9u);
}

TEST_CASE("sd: a write is done only when the card has left the programming state") {
  fixture f;
  REQUIRE(f.up);
  f.sc.busy_status_reads = 5;
  const auto reads = f.sc.status_reads;
  auto c = f.write(40, 4, 0xab);
  REQUIRE(c.status.has_value());
  CHECK_EQ(*c.status, 4u * 512);
  CHECK(f.sc.block(43)[0] == std::byte{0xab});
  CHECK_EQ(f.count(25), 1u);
  CHECK_EQ(f.count(12), 1u);
  CHECK(f.sc.state() == sd::card_state::tran);
  CHECK(f.sc.status_reads - reads >= 6u); // five busy answers, then the ready one
  CHECK_EQ(f.card.stats().blocks_written, 4u);
}

TEST_CASE("sd: a card that stays busy after a write throws io_failure (timed_out)") {
  fixture f;
  REQUIRE(f.up);
  f.sc.busy_status_reads = 1'000'000;
  const time::instant start = f.w.now();
  auto c = f.write(40, 1, 1);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::timed_out);
  CHECK(last_thrown == thrown::io_failure);
  CHECK(f.w.now() - start >= sd::write_limit);
  CHECK_EQ(f.card.stats().busy_timeouts, 1u);
  CHECK_EQ(f.buffers_free(), buf_count);
}

TEST_CASE("sd: a data CRC error fails the read with io_failure; the card is stopped and reused") {
  fixture f;
  REQUIRE(f.up);
  f.fill(9, 0x99);
  f.sc.data_crc_errors = 1;
  auto bad = f.read(8, 4);
  REQUIRE(!bad.status.has_value());
  CHECK(bad.status.error() == io::error::io_failure);
  CHECK(f.sc.state() == sd::card_state::tran); // CMD12 ended the multi-block read
  CHECK_EQ(f.card.stats().recoveries, 1u);
  auto good = f.read(9);
  REQUIRE(good.status.has_value());
  CHECK(good.buffer.bytes()[0] == std::byte{0x99});
}

TEST_CASE("sd: after a failed single-block read the card is not sent CMD12 (it is in tran)") {
  fixture f;
  REQUIRE(f.up);
  f.sc.data_crc_errors = 1;
  auto bad = f.read(8, 1);
  REQUIRE(!bad.status.has_value());
  CHECK(bad.status.error() == io::error::io_failure);
  CHECK(f.sc.log.back() == sd::cmd::send_status); // asked where the card is, nothing more
  CHECK(f.sc.violations.empty());
  CHECK(f.read(9).status.has_value());
}

TEST_CASE("sd: a data CRC error on a write fails it with io_failure") {
  fixture f;
  REQUIRE(f.up);
  f.sc.data_crc_errors = 1;
  auto c = f.write(50, 2, 0x55);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK(f.sc.state() == sd::card_state::tran);
  auto again = f.write(50, 2, 0x56);
  CHECK(again.status.has_value());
}

TEST_CASE("sd: a status error bit (write protection) is a bad response: io_failure") {
  fixture f;
  REQUIRE(f.up);
  f.sc.write_protected = true;
  auto c = f.write(60, 1, 0x66);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK(f.card.stats().status_errors >= 1u);
  CHECK(f.sc.block(60)[0] != std::byte{0x66});
}

TEST_CASE("sd: a response CRC error on a read fails it with io_failure") {
  fixture f;
  REQUIRE(f.up);
  f.sc.response_crc_errors = 1;
  auto c = f.read(5);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK(f.read(5).status.has_value());
}

TEST_CASE("sd: a card removed after init fails requests with io_failure (not_connected)") {
  fixture f;
  REQUIRE(f.up);
  f.host.present = false;
  auto c = f.read(1);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::not_connected);
  CHECK(last_thrown == thrown::io_failure);
  CHECK_EQ(f.buffers_free(), buf_count);
  CHECK(f.card.stats().removed >= 1u);
}

TEST_CASE("sd: a card that stops answering mid-use fails with timed_out") {
  fixture f;
  REQUIRE(f.up);
  f.sc.removed = true; // pulled out where the slot has no card detect
  auto c = f.read(1);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::timed_out);
}

TEST_CASE("sd: a card gone from a slot without card detect fails every later request the same") {
  fixture f;
  REQUIRE(f.up);
  f.sc.removed = true;
  for (int i = 0; i < 3; ++i) { // from the second on, the card is looked for again first
    last_thrown = thrown::none;
    auto c = f.read(1);
    REQUIRE(!c.status.has_value());
    CHECK(c.status.error() == io::error::timed_out);
    CHECK(last_thrown == thrown::io_failure);
  }
}

TEST_CASE("sd: a controller that loses a block and reports success fails the read") {
  fixture f;
  REQUIRE(f.up);
  f.host.lose_read_blocks = 1;
  auto c = f.read(4, 2);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK_EQ(f.card.stats().transfer_errors, 1u);
  CHECK(f.read(4, 2).status.has_value());
}

TEST_CASE("sd: a controller that never completes fails the request at command_limit") {
  fixture f;
  REQUIRE(f.up);
  f.host.hang = true;
  const time::instant start = f.w.now();
  auto c = f.read(1);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::timed_out);
  CHECK(last_thrown == thrown::io_failure);
  CHECK(f.w.now() - start >= sd::command_limit);
  CHECK_EQ(f.buffers_free(), buf_count);
  f.host.hang = false;
  CHECK(f.read(1).status.has_value());
}

TEST_CASE("sd: a second request while one runs is refused with no_buffer_space") {
  fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> a{std::unexpected(io::error::closed), {}};
  io::completion<std::size_t> b{std::unexpected(io::error::closed), {}};
  struct both {
    static task<void> run(fixture& f, io::completion<std::size_t>& a,
                          io::completion<std::size_t>& b) {
      co_await when_all(fixture::read_into(f.card, 1, 1, f.buffer(), {}, a),
                        fixture::read_into(f.card, 2, 1, f.buffer(), {}, b));
    }
  };
  REQUIRE(f.run(both::run(f, a, b)));
  CHECK(a.status.has_value());
  REQUIRE(!b.status.has_value());
  CHECK(b.status.error() == io::error::no_buffer_space);
  CHECK(!b.buffer.empty()); // a value: the lease comes back with it
  CHECK_EQ(f.card.stats().refused_busy, 1u);
}

TEST_CASE("sd: a canceled multi-block read leaves the card in the transfer state") {
  fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  io::cancel_source src;
  struct body {
    // A few passes in (the command and some blocks have moved), the caller gives up.
    static task<void> cancel_after(fixture& f, io::cancel_source& s) {
      for (int i = 0; i < 4; ++i)
        co_await f.ex.yield();
      s.request_cancel();
    }
    static task<void> run(fixture& f, io::cancel_source& s, io::completion<std::size_t>& o) {
      co_await when_all(fixture::read_into(f.card, 0, 64, f.buffer(), s.token(), o),
                        cancel_after(f, s));
    }
  };
  REQUIRE(f.run(body::run(f, src, out)));
  REQUIRE(!out.status.has_value());
  CHECK(out.status.error() == io::error::canceled);
  CHECK(!out.buffer.empty());
  CHECK(f.sc.state() == sd::card_state::tran);
  CHECK(f.read(3).status.has_value());
}

// --- status errors, lost cards (review 2026-12-12-p13b-sd-lan95xx: P13BS-1, 2, 3, 9, 14,
// 15, 16) -----------------------------------------------------------------------------------

namespace {
// sim_host with error bits ORed into the response of the next command `index` (with
// `only_in_prg`: only one sent while the card is programming), once.
struct injecting_host {
  sim_card& sc;
  sim_host& h;
  std::uint8_t index = 0xff;
  std::uint32_t bits = 0;
  bool only_in_prg = false;
  sd::request::complete_fn orig = nullptr;
  static inline injecting_host* self = nullptr;

  bool card_present() const noexcept { return h.card_present(); }
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept { return h.set_clock(hz); }
  io::result<void> set_bus_width(std::uint8_t w) noexcept { return h.set_bus_width(w); }
  bool poll() noexcept { return h.poll(); }
  static void hooked(sd::request& q) noexcept {
    if (q.status)
      q.response[0] |= self->bits;
    self->bits = 0;
    q.on_complete = self->orig;
    self->orig(q);
  }
  void submit(sd::request& r) noexcept {
    if (bits != 0 && orig == nullptr && r.cmd.index == index &&
        (!only_in_prg || sc.state() == sd::card_state::prg)) {
      orig = r.on_complete;
      self = this;
      r.on_complete = &hooked;
    }
    h.submit(r);
  }
};

struct inj_fixture {
  explicit inj_fixture(sd::testing::card_options o = {}) : sc(o) {}
  sim_card sc;
  sim_host host{sc};
  injecting_host ih{sc, host};
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  sd::card<injecting_host, exec::executor> card{ih, ex};
  aligned_pool buffers;

  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 2'000'000)
        return false;
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= ih.poll();
      if (progress)
        continue;
      const time::instant d = ex.next_timer();
      if (d == time::instant::max())
        return false;
      w.wait(d);
    }
    return true;
  }
};

template <class C>
task<void> init_task(C& c, io::result<void>& out) {
  out = co_await c.init({});
}
template <class C>
task<void> write_task(C& c, std::uint64_t lba, lease l, io::completion<std::size_t>& out) {
  co_await settle(c.write_blocks(lba, std::move(l)), out);
}
} // namespace

TEST_CASE("sd: an error bit a CMD13 reports during programming fails the write (injected)") {
  inj_fixture f;
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(init_task(f.card, up)));
  REQUIRE(up.has_value());
  // CC_ERROR and the other X-type bits are found during programming and cleared when read
  // (4.10.1, clear condition C): the first CMD13 after the write carries it, the card still
  // in prg; the later ones (tran) do not.
  f.sc.busy_status_reads = 2;
  f.ih.index = sd::cmd::send_status;
  f.ih.bits = sd::status::cc_error;
  f.ih.only_in_prg = true;
  lease l = f.buffers.pool.try_acquire();
  std::memset(l.append(512).data(), 0x5a, 512);
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  REQUIRE(f.run(write_task(f.card, 7, std::move(l), out)));
  CHECK_EQ(f.ih.bits, 0u);        // the error was reported to the driver
  CHECK(!out.status.has_value()); // P13BS-1: it completed as a success
}

TEST_CASE("sd: a version 1 card reporting CMD8 as ILLEGAL_COMMAND still initializes (injected)") {
  sd::testing::card_options o;
  o.version2 = false;
  o.high_capacity = false;
  inj_fixture f(o);
  // CMD8 is illegal to a version 1 card: no answer, ILLEGAL_COMMAND in the next response
  // (the model's own illegal() reports every other illegal command this way).
  f.ih.index = sd::cmd::app_cmd;
  f.ih.bits = sd::status::illegal_command;
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(init_task(f.card, up)));
  CHECK(up.has_value()); // P13BS-2: io_failure from app_command's error-bit check
}

TEST_CASE("sd: init refused while a read runs leaves the card usable") {
  fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> a{std::unexpected(io::error::closed), {}};
  io::result<void> b = std::unexpected(io::error::closed);
  struct both {
    static task<void> run(fixture& f, io::completion<std::size_t>& a, io::result<void>& b) {
      co_await when_all(fixture::read_into(f.card, 1, 1, f.buffer(), {}, a),
                        fixture::init_into(f.card, b));
    }
  };
  REQUIRE(f.run(both::run(f, a, b)));
  CHECK(a.status.has_value());
  REQUIRE(!b.has_value());
  CHECK(b.error() == io::error::no_buffer_space);
  CHECK(f.card.ready());               // P13BS-3: the refused init cleared ready_
  CHECK(f.read(2).status.has_value()); // and this failed with closed
}

TEST_CASE("sd: a programming error in a status read while the card is in prg fails the write") {
  for (std::uint32_t blocks : {1u, 4u}) {
    fixture f;
    REQUIRE(f.up);
    f.sc.busy_status_reads = 3;
    f.sc.program_error = sd::status::cc_error;
    auto c = f.write(30, blocks, 0x3c);
    REQUIRE(!c.status.has_value());
    CHECK(c.status.error() == io::error::io_failure);
    CHECK_EQ(f.sc.program_error, 0u); // reported, and cleared by the read
    CHECK(f.card.stats().status_errors >= 1u);
    CHECK(f.sc.state() == sd::card_state::tran); // waited out, not abandoned in prg
    CHECK(f.write(30, blocks, 0x3d).status.has_value());
  }
}

TEST_CASE("sd: a programming error in the status that shows the card back in tran fails it") {
  fixture f;
  REQUIRE(f.up);
  f.sc.program_error = sd::status::wp_violation;
  f.sc.program_error_late = true;
  auto c = f.write(31, 2, 0x3e);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK_EQ(f.sc.program_error, 0u);
}

TEST_CASE("sd: a CMD55 the card does not take as one fails init before any ACMD41") {
  fixture f({}, false);
  f.sc.cmd55_without_app_cmd = true;
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::io_failure);
  CHECK_EQ(f.count(41), 0u);  // nothing sent as a plain CMD41
  CHECK_EQ(f.count(141), 0u); // nor as ACMD41
}

TEST_CASE("sd: error bits in CMD3's R6 fail init with io_failure") {
  fixture f({}, false);
  f.sc.r6_status = 1u << 13; // ERROR
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::io_failure);
  CHECK(f.card.stats().status_errors >= 1u);
  CHECK_EQ(f.count(9), 0u); // stopped at CMD3
}

TEST_CASE("sd: a failed read throws io_failure with the lease back in its pool") {
  fixture f;
  REQUIRE(f.up);
  f.sc.data_crc_errors = 1; // the first block arrives, with a bad CRC
  auto c = f.read(8, 4);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK(last_thrown == thrown::io_failure);
  CHECK_EQ(f.buffers_free(), buf_count);
}

TEST_CASE("sd: a card pulled and put back where there is no card detect is identified again") {
  fixture f;
  REQUIRE(f.up);
  f.sc.removed = true;
  auto gone = f.read(1);
  REQUIRE(!gone.status.has_value());
  CHECK(gone.status.error() == io::error::timed_out);
  f.sc.removed = false;
  f.sc.o_.rca = 0x1234; // another card, or the same one powered up again
  f.sc.power_cycle();
  f.fill(5, 0x55);
  auto c = f.read(5);
  REQUIRE(c.status.has_value());
  CHECK(c.buffer.bytes()[0] == std::byte{0x55});
  CHECK_EQ(f.card.info().rca, 0x1234u);
  CHECK_EQ(f.card.stats().reidentified, 1u);
  CHECK(f.sc.state() == sd::card_state::tran);
}

TEST_CASE("sd: a card removed and inserted where the slot reports it is identified again") {
  fixture f;
  REQUIRE(f.up);
  f.host.present = false;
  auto gone = f.write(2, 1, 1);
  REQUIRE(!gone.status.has_value());
  CHECK(gone.status.error() == io::error::not_connected);
  auto still = f.read(2); // the next request finds no card either
  REQUIRE(!still.status.has_value());
  CHECK(still.status.error() == io::error::not_connected);
  f.host.present = true;
  f.sc.power_cycle();
  CHECK(f.write(2, 1, 2).status.has_value());
  CHECK(f.sc.block(2)[0] == std::byte{2});
  CHECK_EQ(f.card.stats().reidentified, 1u);
}

TEST_CASE("sd: a card that only timed out once is checked, not identified again") {
  fixture f;
  REQUIRE(f.up);
  f.sc.no_answer.insert(sd::cmd::read_single_block);
  REQUIRE(!f.read(1).status.has_value());
  f.sc.no_answer.clear();
  const auto before = f.count(2);
  CHECK(f.read(1).status.has_value());
  CHECK_EQ(f.count(2), before); // no CMD2: the card answered CMD13 in tran
  CHECK_EQ(f.card.stats().reidentified, 0u);
}
