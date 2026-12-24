// i2c: the simulated controller against the contract suite (with 10-bit addressing and
// every fault hook, and as a 7-bit-only controller with no hooks), its rate and bus
// timing (START, address and data bytes, repeated STARTs, clock stretching), the queue,
// abandoned transactions, and each fault on its own: arbitration on the address, a
// stretch inside the bound, recovery of a stuck bus, a stall.
#include <vtr/coro/detached.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/i2c/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>

using namespace vtr;
using i2c::address;
using i2c::error;
using i2c::message;
using i2c::testing::recorder;

namespace {

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

template <class C>
bool drive(C& c, task<void> t, int max_steps = 100000) {
  done_hook hook;
  start_detached(std::move(t), &hook);
  for (int i = 0; i < max_steps && !hook.done; ++i) {
    if (c.poll())
      continue;
    const time::instant due = c.next_due();
    if (due == time::instant::max())
      break;
    c.advance_to(due);
  }
  return hook.done;
}

template <class C>
void settle(C& c) {
  for (int i = 0; i < 1000; ++i)
    if (!c.poll()) {
      if (c.next_due() == time::instant::max())
        return;
      c.advance_to(c.next_due());
    }
}

using ctl4 = i2c::sim::controller<4>;

// Every hook of the contract.
struct full_fixture {
  explicit full_fixture(i2c::sim::options o = {}) : ctl(o) {
    ctl.connect(address::seven(0x50), t50);
    ctl.connect(address::seven(0x51), t51);
    ctl.connect(address::ten(0x123), t123);
  }
  using controller_type = ctl4;
  fixed_buffer_pool<64, 16> pool;
  recorder t50, t51, t123;
  ctl4 ctl;
  ctl4& controller() { return ctl; }
  recorder& target() { return t50; }
  recorder& second() { return t51; }
  recorder& ten_bit_target() { return t123; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, std::move(t)); }
  void lose_arbitration(std::uint32_t after) { ctl.lose_arbitration(after); }
  void stretch_past_bound(std::uint32_t at) { ctl.stretch(at, time::milliseconds(30)); }
  void stick_bus(bool recoverable) { ctl.stick_bus(recoverable ? 5 : 100); }
  void unstick_bus() { ctl.unstick_bus(); }
  void inject(error e) { ctl.fail_next(e); }
};

// A 7-bit-only controller and none of the optional hooks.
struct plain_fixture {
  plain_fixture() : ctl(opts()) {
    ctl.connect(address::seven(0x50), t50);
    ctl.connect(address::seven(0x51), t51);
  }
  static i2c::sim::options opts() {
    i2c::sim::options o;
    o.ten_bit = false;
    o.max_hz = 400'000;
    return o;
  }
  using controller_type = ctl4;
  fixed_buffer_pool<64, 16> pool;
  recorder t50, t51;
  ctl4 ctl;
  ctl4& controller() { return ctl; }
  recorder& target() { return t50; }
  recorder& second() { return t51; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, std::move(t)); }
};

static_assert(i2c::controller<ctl4>);
static_assert(i2c::device<ctl4::device>);

template <class F>
void contract(F& f, const char* name) {
  const auto r = i2c::testing::run_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  i2c contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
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
task<void> send(D& d, lease l, message m, i2c::completion& out, io::cancel_token t = {}) {
  out = co_await d.transfer(std::move(l), m, t);
}

// Holds SCL a fixed time before each byte.
class slow_target final : public i2c::sim::target {
public:
  bool start(bool) noexcept override { return true; }
  bool write(std::uint8_t) noexcept override { return true; }
  std::uint8_t read(bool) noexcept override { return 0; }
  std::uint32_t stretch_ns() noexcept override { return 1000; }
};

} // namespace

TEST_CASE("i2c: the simulated controller passes the contract with every fault hook") {
  for (const char* name : i2c::testing::case_names) {
    full_fixture f;
    contract(f, name);
  }
}

TEST_CASE("i2c: a 7-bit-only controller passes the contract") {
  for (const char* name : i2c::testing::case_names) {
    plain_fixture f;
    contract(f, name);
  }
  plain_fixture f;
  CHECK_EQ(f.ctl.attach({address::ten(0x123), 100'000}).error(), error::unsupported);
}

TEST_CASE("i2c: the bus runs at the lower of the controller's and the device's rate") {
  plain_fixture f; // 400 kHz at most, 10 kHz at least
  auto fast = f.ctl.attach({address::seven(0x50), 1'000'000});
  auto slow = f.ctl.attach({address::seven(0x51), 100'000});
  REQUIRE(fast.has_value());
  REQUIRE(slow.has_value());
  CHECK_EQ(fast->clock_hz(), 400'000u);
  CHECK_EQ(slow->clock_hz(), 100'000u);
  CHECK_EQ(f.ctl.attach({address::seven(0x52), 5'000}).error(), error::unsupported);
}

TEST_CASE("i2c: bus time is START, nine clocks a byte, repeated START and STOP") {
  full_fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000}); // 10 us a clock
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 3), message::write_read(1, 2), c)));
  REQUIRE(c.status.has_value());
  const auto& r = f.ctl.last();
  // START, address, 1 byte; repeated START, address, 2 bytes; STOP.
  CHECK_EQ((r.end - r.start).ns, 10'000 * (1 + 9 + 9 + 1 + 9 + 18 + 1));
  CHECK(r.stop_sent);
  // A 10-bit read after a repeated START sends the address's first byte again.
  auto t = f.ctl.attach({address::ten(0x123), 100'000});
  REQUIRE(t.has_value());
  CHECK(f.run(send(*t, filled(f, 2), message::write_read(1, 1), c)));
  const auto& r10 = f.ctl.last();
  CHECK_EQ((r10.end - r10.start).ns, 10'000 * (1 + 18 + 9 + 1 + 27 + 9 + 1));
}

TEST_CASE("i2c: clock stretching inside the bound only adds time") {
  full_fixture f;
  slow_target slow;
  REQUIRE(f.ctl.connect(address::seven(0x40), slow));
  auto d = f.ctl.attach({address::seven(0x40), 100'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK(c.status.has_value());
  CHECK_EQ((f.ctl.last().end - f.ctl.last().start).ns, 10'000 * (1 + 9 + 18 + 1) + 2 * 1000);
  // Past the bound: clock_stretch_timeout after the bound, at the byte it held.
  f.ctl.stretch(0, time::milliseconds(26));
  const auto t0 = f.ctl.now();
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error(), error::clock_stretch_timeout);
  CHECK_EQ(c.transferred, 0u);
  CHECK((f.ctl.now() - t0).ns >= time::milliseconds(25).ns);
}

TEST_CASE("i2c: arbitration lost on the address sends nothing and no STOP") {
  full_fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.ctl.lose_arbitration(0);
  const auto s0 = f.t50.starts;
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error(), error::arbitration_lost);
  CHECK_EQ(c.transferred, 0u);
  CHECK_EQ(f.t50.starts, s0);
  CHECK(!f.ctl.last().stop_sent);
}

TEST_CASE("i2c: arbitration lost mid-data reports the bytes moved and sends no STOP") {
  full_fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.ctl.lose_arbitration(2);
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
  CHECK_EQ(c.status.error(), error::arbitration_lost);
  CHECK_EQ(c.transferred, 2u);
  CHECK(!f.ctl.last().stop_sent);
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c))); // the next one is clean
  CHECK(c.status.has_value());
  CHECK(f.ctl.last().stop_sent);
}

TEST_CASE("i2c: a stuck bus freed by recovery is counted; one not freed stays stuck") {
  full_fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.ctl.stick_bus(9); // nine clocks free it, exactly
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.ctl.recoveries(), 1u);
  f.ctl.stick_bus(10);
  for (int i = 0; i < 2; ++i) { // every transaction until it is cleared
    CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
    CHECK_EQ(c.status.error(), error::bus_stuck);
  }
  CHECK_EQ(f.ctl.recoveries(), 1u);
}

TEST_CASE("i2c: a stalled controller fails each transaction with timeout at its bound") {
  i2c::sim::options o;
  o.bound = time::milliseconds(3);
  full_fixture f(o);
  f.ctl.stall = true;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  const auto t0 = f.ctl.now();
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ((f.ctl.now() - t0).ns, time::milliseconds(3).ns);
}

TEST_CASE("i2c: a full queue refuses at once; an abandoned transaction keeps its lease") {
  struct small {
    fixed_buffer_pool<64, 4> pool;
    recorder t;
    i2c::sim::controller<1, 2> ctl;
  } s;
  REQUIRE(s.ctl.connect(address::seven(0x50), s.t));
  auto d = s.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  auto one = [&] {
    lease l = s.pool.try_acquire();
    l.append(1);
    return l;
  };
  i2c::completion c1, c2, c3;
  done_hook h3;
  {
    auto t1 = send(*d, one(), message::write(1), c1);
    t1.handle().resume();
    start_detached(send(*d, one(), message::write(1), c2));
    start_detached(send(*d, one(), message::write(1), c3), &h3);
    CHECK(h3.done);
    CHECK_EQ(c3.status.error(), error::no_buffer_space);
    c3.buffer.reset();
    s.ctl.poll(); // the first is on the bus
  } // its task is destroyed: abandoned
  CHECK_EQ(s.ctl.table_stats().abandoned, 1u);
  CHECK_EQ(s.pool.available(), 2u); // two leases still in the controller
  settle(s.ctl);
  CHECK_EQ(s.ctl.in_flight(), 0u);
  CHECK(c2.status.has_value());
  c2.buffer.reset();
  CHECK_EQ(s.pool.available(), 4u);
}

TEST_CASE("i2c: address validity and the request check") {
  static_assert(address::seven(0x08).valid() && address::seven(0x77).valid());
  static_assert(!address::seven(0x07).valid() && !address::seven(0x78).valid());
  static_assert(address::ten(0).valid() && address::ten(0x3ff).valid() &&
                !address::ten(0x400).valid());
  static_assert(i2c::check(0, message::probe()).has_value());
  static_assert(!i2c::check(0, message::read(0)).has_value());
  static_assert(!i2c::check(1, message::write(1).then(i2c::segment_kind::read, 0)).has_value());
  static_assert(i2c::check(5, message::write_read(2, 3)).has_value());
}

TEST_CASE("i2c: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(error::canceled, error::bus_stuck), "");
}
