// spi: the simulated controller against the contract suite (with every capability, and
// with a narrow block: mode 0 only, 8-bit words, MSB first, full duplex), its divider,
// timing (chip-select setup, hold and idle, word time), queue order and depth, cancels at
// a word boundary and abandoned transactions, and its faults (stall, stuck MISO, no
// target).
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi/spi.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>

using namespace vtr;
using spi::error;
using spi::message;
using spi::testing::recorder;

namespace {

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// Polls, and moves virtual time to the next thing due when nothing is ready.
template <class C>
bool drive(C& c, task<void> t, int max_steps = 100000) {
  done_hook hook;
  start_detached(std::move(t), &hook);
  for (int i = 0; i < max_steps && !hook.done; ++i) {
    if (c.poll())
      continue;
    const time::instant due = c.next_due();
    if (due == time::instant::max())
      break; // nothing pending and the task still waits: a hang
    c.advance_to(due);
  }
  return hook.done;
}

template <std::size_t Depth = 8>
struct fixture {
  explicit fixture(spi::sim::options o = {}) : ctl(o) {
    ctl.connect(0, &t0);
    ctl.connect(1, &t1);
  }
  using controller_type = spi::sim::controller<2, Depth>;
  fixed_buffer_pool<256, 16> pool;
  recorder t0, t1;
  controller_type ctl;
  controller_type& controller() { return ctl; }
  recorder& target(std::uint32_t cs) { return cs == 0 ? t0 : t1; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, std::move(t)); }
  void inject(error e, std::uint32_t after) { ctl.fail_next(e, after); }
};

static_assert(spi::controller<spi::sim::controller<2>>);
static_assert(spi::device<spi::sim::controller<2>::device>);

template <class F>
void contract(F& f, const char* name) {
  const auto r = spi::testing::run_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  spi contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}

spi::sim::options narrow() {
  spi::sim::options o;
  o.min_word_bits = 8;
  o.max_word_bits = 8;
  o.modes = 1;
  o.lsb_first = false;
  o.half_duplex = false;
  o.cs_active_high = false;
  return o;
}

template <class F>
lease filled(F& f, std::uint32_t n, std::uint8_t first = 1) {
  lease l = f.buffer();
  auto s = l.append(n);
  for (std::uint32_t i = 0; i < n; ++i)
    s[i] = static_cast<std::byte>(first + i);
  return l;
}

template <class D>
task<void> send(D& d, lease l, message m, spi::completion& out, io::cancel_token t = {}) {
  out = co_await d.transfer(std::move(l), m, t);
}

task<void> all3(task<void> a, task<void> b, task<void> c) {
  co_await when_all(std::move(a), std::move(b), std::move(c));
}

// Polls and moves time until `done` or nothing is left to do.
template <class C>
void settle(C& c, const bool& done) {
  for (int i = 0; i < 1000 && !done; ++i)
    if (!c.poll()) {
      if (c.next_due() == time::instant::max())
        return;
      c.advance_to(c.next_due());
    }
}

} // namespace

TEST_CASE("spi: the simulated controller passes the contract") {
  for (const char* name : spi::testing::case_names) {
    fixture<> f;
    contract(f, name);
  }
}

TEST_CASE("spi: a narrow controller (mode 0, 8-bit, MSB first) passes the contract") {
  for (const char* name : spi::testing::case_names) {
    fixture<> f(narrow());
    contract(f, name);
  }
}

TEST_CASE("spi: attach refuses what the controller cannot do with unsupported") {
  spi::sim::controller<2> c(narrow());
  spi::device_config cfg{.max_hz = 1'000'000};
  cfg.word_bits = 16;
  CHECK_EQ(c.attach(cfg).error(), error::unsupported);
  cfg.word_bits = 8;
  cfg.mode = spi::mode::mode3;
  CHECK_EQ(c.attach(cfg).error(), error::unsupported);
  cfg.mode = spi::mode::mode0;
  cfg.cs = spi::cs_polarity::active_high;
  CHECK_EQ(c.attach(cfg).error(), error::unsupported);
  cfg.cs = spi::cs_polarity::active_low;
  cfg.duplex = spi::duplex::half;
  CHECK_EQ(c.attach(cfg).error(), error::unsupported);
  cfg.duplex = spi::duplex::full;
  cfg.order = spi::bit_order::lsb_first;
  CHECK_EQ(c.attach(cfg).error(), error::unsupported);
  cfg.order = spi::bit_order::msb_first;
  cfg.max_hz = 1000; // below 250 MHz / 65536
  CHECK_EQ(c.attach(cfg).error(), error::unsupported);
  cfg.max_hz = 3815; // 250 MHz / 65536 = 3814.7: the slowest rate, at its limit
  CHECK(c.attach(cfg).has_value());
}

TEST_CASE("spi: the divider picks the fastest rate at or below the device's limit") {
  spi::sim::controller<1> c;
  CHECK_EQ(c.rate_for(1'000'000), 1'000'000u);     // 250 MHz / 250
  CHECK_EQ(c.rate_for(999'999), 996'015u);         // / 251
  CHECK_EQ(c.rate_for(400'000'000), 125'000'000u); // the smallest divider is 2
  CHECK_EQ(c.rate_for(0), 0u);
  auto d = c.attach({.max_hz = 7'000'000});
  REQUIRE(d.has_value());
  CHECK(d->clock_hz() <= 7'000'000u);
  CHECK_EQ(d->clock_hz(), 6'944'444u); // 250 MHz / 36
}

TEST_CASE("spi: a transaction takes setup, its words at the clock, and hold") {
  fixture<> f;
  auto d = f.ctl.attach(
      {.max_hz = 1'000'000, .cs_setup_ns = 500, .cs_hold_ns = 700, .cs_idle_ns = 10'000});
  REQUIRE(d.has_value());
  spi::completion a, b;
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), a)));
  CHECK(a.status.has_value());
  const auto first = f.ctl.last();
  // 4 words of 8 bits at 1 MHz: 32 us, plus 0.5 and 0.7 us.
  CHECK_EQ((first.end - first.start).ns, 32'000 + 500 + 700);
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), b)));
  const auto second = f.ctl.last();
  CHECK((second.start - first.end).ns >= 10'000); // the chip select stayed idle
}

TEST_CASE("spi: another device's transaction does not wait for this one's idle time") {
  fixture<> f;
  auto a = f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000, .cs_idle_ns = 50'000});
  auto b = f.ctl.attach({.chip_select = 1, .max_hz = 1'000'000});
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  spi::completion ca, cb;
  CHECK(f.run(send(*a, filled(f, 1), message::write(1), ca)));
  const auto end_a = f.ctl.last().end;
  CHECK(f.run(send(*b, filled(f, 1), message::write(1), cb)));
  CHECK_EQ(f.ctl.last().start, end_a);
}

TEST_CASE("spi: transactions run in submission order across devices") {
  fixture<> f;
  auto a = f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000});
  auto b = f.ctl.attach({.chip_select = 1, .max_hz = 2'000'000});
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  spi::completion c1, c2, c3;
  CHECK(f.run(all3(send(*a, filled(f, 2), message::write(2), c1),
                   send(*b, filled(f, 2), message::write(2), c2),
                   send(*a, filled(f, 2, 9), message::write(2), c3))));
  REQUIRE(f.ctl.transactions() == 3u);
  CHECK_EQ(f.ctl.last(2).config.chip_select, 0u);
  CHECK_EQ(f.ctl.last(1).config.chip_select, 1u);
  CHECK_EQ(f.ctl.last(1).hz, 2'000'000u); // reconfigured for the second device
  CHECK_EQ(f.ctl.last(0).config.chip_select, 0u);
  CHECK(f.t0.got({9, 10}));
}

TEST_CASE("spi: a full queue refuses at once with no_buffer_space and the lease back") {
  fixture<2> f;
  auto d = f.ctl.attach({.max_hz = 1'000'000});
  REQUIRE(d.has_value());
  spi::completion c1, c2, c3;
  done_hook h1, h2, h3;
  start_detached(send(*d, filled(f, 1), message::write(1), c1), &h1);
  start_detached(send(*d, filled(f, 1), message::write(1), c2), &h2);
  start_detached(send(*d, filled(f, 1), message::write(1), c3), &h3);
  CHECK(h3.done); // completed without waiting
  CHECK_EQ(c3.status.error(), error::no_buffer_space);
  CHECK(!c3.buffer.empty());
  settle(f.ctl, h2.done);
  CHECK(h1.done);
  CHECK(c1.status.has_value());
  CHECK(c2.status.has_value());
}

TEST_CASE("spi: a cancel mid-transaction stops at a word, reports what moved") {
  fixture<> f;
  auto d = f.ctl.attach({.max_hz = 1'000'000});
  REQUIRE(d.has_value());
  io::cancel_source src;
  spi::completion c;
  done_hook h;
  start_detached(send(*d, filled(f, 8), message::exchange(8), c, src.token()), &h);
  f.ctl.poll(); // started
  CHECK(f.t0.selected);
  f.ctl.advance_to(f.ctl.now() + time::nanoseconds(3 * 8000 + 100)); // three words in
  src.request_cancel();
  CHECK(!h.done); // the cancel callback only asks
  f.ctl.poll();
  REQUIRE(h.done);
  CHECK_EQ(c.status.error(), error::canceled);
  CHECK_EQ(c.transferred, 3u);
  CHECK_EQ(f.t0.received_count, 3u);
  CHECK(!f.t0.selected);
  CHECK_EQ(c.buffer.size(), 8u);
}

TEST_CASE("spi: a controller that lets a canceled transaction finish reports it done") {
  fixture<> f;
  f.ctl.cancel_finishes = true;
  auto d = f.ctl.attach({.max_hz = 1'000'000});
  REQUIRE(d.has_value());
  io::cancel_source src;
  spi::completion c;
  done_hook h;
  start_detached(send(*d, filled(f, 4), message::write(4), c, src.token()), &h);
  f.ctl.poll();
  src.request_cancel();
  settle(f.ctl, h.done);
  REQUIRE(h.done);
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 4u);
}

TEST_CASE("spi: an abandoned transaction keeps its buffer until it ends") {
  fixture<> f;
  auto d = f.ctl.attach({.max_hz = 1'000'000});
  REQUIRE(d.has_value());
  const auto free_before = f.pool.available();
  {
    spi::completion c;
    auto t = send(*d, filled(f, 4), message::write(4), c);
    t.handle().resume();
    f.ctl.poll(); // started
    CHECK_EQ(f.pool.available(), free_before - 1);
  } // the awaiting task is destroyed mid-transaction
  CHECK_EQ(f.pool.available(), free_before - 1); // the controller still holds the lease
  CHECK_EQ(f.ctl.table_stats().abandoned, 1u);
  const bool never = false;
  settle(f.ctl, never);
  CHECK_EQ(f.ctl.in_flight(), 0u);
  CHECK_EQ(f.pool.available(), free_before);
  CHECK(!f.t0.selected);
}

TEST_CASE("spi: a stalled controller fails each transaction with timeout at its bound") {
  spi::sim::options o;
  o.bound = time::milliseconds(5);
  fixture<> f(o);
  f.ctl.stall = true;
  auto d = f.ctl.attach({.max_hz = 1'000'000});
  REQUIRE(d.has_value());
  spi::completion c;
  const auto t0 = f.ctl.now();
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(c.transferred, 0u);
  CHECK_EQ((f.ctl.now() - t0).ns, time::milliseconds(5).ns);
  f.ctl.stall = false;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("spi: a stuck MISO line and a missing target read as the line's level") {
  fixture<> f;
  f.ctl.connect(1, nullptr);
  auto a = f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000});
  auto b = f.ctl.attach({.chip_select = 1, .max_hz = 1'000'000});
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  spi::completion c;
  CHECK(f.run(send(*b, filled(f, 2), message::read(2), c)));
  CHECK(c.buffer.bytes()[0] == std::byte{0xff}); // pulled up
  f.ctl.stick_miso(false);
  f.t0.respond({0x5a, 0x5a});
  CHECK(f.run(send(*a, filled(f, 2), message::read(2), c)));
  CHECK(c.buffer.bytes()[1] == std::byte{0x00});
  f.ctl.unstick_miso();
  f.t0.respond({0x5a});
  CHECK(f.run(send(*a, filled(f, 1), message::read(1), c)));
  CHECK(c.buffer.bytes()[0] == std::byte{0x5a});
}

TEST_CASE("spi: a fault after some bytes reports how many moved") {
  fixture<> f;
  auto d = f.ctl.attach({.max_hz = 1'000'000});
  REQUIRE(d.has_value());
  f.ctl.fail_next(error::fault, 2);
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
  CHECK_EQ(c.status.error(), error::fault);
  CHECK_EQ(c.transferred, 2u);
  CHECK(f.t0.got({1, 2}));
}

TEST_CASE("spi: word helpers store little-endian and mask to the word size") {
  std::array<std::byte, 8> b{};
  spi::store_word(b, 1, 12, 0xffff);
  CHECK(b[2] == std::byte{0xff});
  CHECK(b[3] == std::byte{0x0f});
  CHECK_EQ(spi::load_word(b, 1, 12), 0xfffu);
  spi::store_word(b, 1, 32, 0x12345678);
  CHECK_EQ(spi::load_word(b, 1, 32), 0x12345678u);
  CHECK_EQ(spi::sim::reverse_bits(0x1, 12), 0x800u);
  static_assert(spi::word_bytes(1) == 1 && spi::word_bytes(9) == 2 && spi::word_bytes(17) == 4);
}

TEST_CASE("spi: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(error::canceled, error::timed_out), "");
}
