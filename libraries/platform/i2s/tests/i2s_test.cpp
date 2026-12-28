// i2s: the simulated controller against the contract suite (every format, and a narrow
// block: I²S 16-bit only, clock controller only), its clock (the divided frame rate,
// frame timing), the stream's gaps counted, cancels at a frame boundary, a port closed with
// operations pending, abandoned operations, a full queue, and its faults (no clock in the
// target role, an injected failure).
#include <vtr/coro/detached.hpp>
#include <vtr/i2s/i2s.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/i2s/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>

using namespace vtr;
using i2s::error;
using i2s::testing::wire;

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

using ctl8 = i2s::sim::controller<8>;

struct fixture {
  explicit fixture(i2s::sim::options o = {}) : ctl(o) { ctl.connect(&far, &far); }
  using controller_type = ctl8;
  fixed_buffer_pool<256, 16> pool;
  wire far;
  ctl8 ctl;
  ctl8& controller() { return ctl; }
  wire& far_end() { return far; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, std::move(t)); }
  void pass(std::uint32_t frames) {
    ctl.advance_to(ctl.now() + (ctl.frame_time({}, frames) - time::instant{}));
  }
  void inject(error e) { ctl.fail_next(e); }
};

static_assert(i2s::controller<ctl8>);
static_assert(i2s::port<ctl8::port>);

// The simulated controller with the wires of a loudspeaker alone: its port has no read.
class speaker {
public:
  class port_type {
  public:
    explicit port_type(ctl8::port&& of) noexcept : of_(std::move(of)) {}
    auto write(lease buffer, io::cancel_token stop = {}) noexcept {
      return of_.write(std::move(buffer), stop);
    }
    [[nodiscard]] const i2s::stream_config& config() const noexcept { return of_.config(); }
    [[nodiscard]] std::uint32_t frame_rate() const noexcept { return of_.frame_rate(); }
    void stop() noexcept { of_.stop(); }

  private:
    ctl8::port of_;
  };
  explicit speaker(ctl8& of) noexcept : of_(&of) {}
  i2s::result<port_type> open(const i2s::stream_config& form) noexcept {
    auto port = of_->open(form);
    if (!port)
      return std::unexpected(port.error());
    return port_type(std::move(*port));
  }
  bool poll() noexcept { return of_->poll(); }

private:
  ctl8* of_;
};
struct speaker_fixture : fixture {
  using controller_type = speaker;
  speaker loud{ctl};
  speaker& controller() { return loud; }
};

template <class F>
void contract(F& f, const char* name) {
  const auto r = i2s::testing::run_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  i2s contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}

i2s::sim::options narrow() {
  i2s::sim::options o;
  o.formats = 1; // I²S only
  o.target_role = false;
  return o;
}

lease frames16(fixture& f, std::uint32_t frames, std::int16_t first = 1) {
  lease l = f.buffer();
  auto s = l.append(frames * 4);
  for (std::uint32_t i = 0; i < 2 * frames; ++i)
    i2s::store_sample(s, i, 16, static_cast<std::int16_t>(first + i));
  return l;
}

template <class P>
task<void> write(P& p, lease l, i2s::completion& out, io::cancel_token t = {}) {
  out = co_await p.write(std::move(l), t);
}

} // namespace

TEST_CASE("i2s: the simulated controller passes the contract") {
  for (const char* name : i2s::testing::case_names) {
    fixture f;
    contract(f, name);
  }
}

TEST_CASE("i2s: a controller that only plays is one, and passes the contract") {
  CHECK(i2s::controller<speaker>);
  CHECK(i2s::output<speaker::port_type>);
  CHECK(!i2s::input<speaker::port_type>);
  CHECK(!i2s::port<speaker::port_type>);
  for (const char* name : i2s::testing::case_names) {
    speaker_fixture f;
    contract(f, name);
  }
}

TEST_CASE("i2s: a narrow controller (I2S only, clock controller) passes the contract") {
  for (const char* name : i2s::testing::case_names) {
    fixture f(narrow());
    contract(f, name);
  }
  fixture f(narrow());
  i2s::stream_config c;
  c.format = i2s::format::dsp_a;
  CHECK_EQ(f.ctl.open(c).error(), error::unsupported);
  c = {};
  c.role = i2s::role::target;
  CHECK_EQ(f.ctl.open(c).error(), error::unsupported);
  c = {};
  c.frame_rate = 400'000;
  CHECK_EQ(f.ctl.open(c).error(), error::unsupported);
}

TEST_CASE("i2s: the frame rate is what the divider reaches, and frames take its time") {
  fixture f;
  i2s::stream_config c;
  c.frame_rate = 44'100; // 24.576 MHz / 17 / 32 bits a frame
  auto p = f.ctl.open(c);
  REQUIRE(p.has_value());
  CHECK_EQ(p->frame_rate(), 45'176u);
  CHECK_EQ(f.ctl.bit_clock_hz(), 24'576'000u / 17);
  p = ctl8::port{};
  auto q = f.ctl.open({}); // 48 kHz exactly: 24.576 MHz / 16 / 32
  REQUIRE(q.has_value());
  CHECK_EQ(q->frame_rate(), 48'000u);
  i2s::completion done;
  const auto t0 = f.ctl.now();
  CHECK(f.run(write(*q, frames16(f, 48), done)));
  CHECK(done.status.has_value());
  CHECK_EQ((f.ctl.now() - t0).ns, 1'000'000); // 48 frames at 48 kHz: 1 ms
}

TEST_CASE("i2s: writes queued together play one after the other, never overlapping") {
  fixture f;
  auto p = f.ctl.open({});
  REQUIRE(p.has_value());
  i2s::completion a, b;
  done_hook ha, hb;
  const auto t0 = f.ctl.now();
  start_detached(write(*p, frames16(f, 24), a), &ha);
  start_detached(write(*p, frames16(f, 24), b), &hb);
  settle(f.ctl);
  REQUIRE(ha.done);
  REQUIRE(hb.done);
  CHECK(a.status.has_value() && b.status.has_value());
  CHECK_EQ((f.ctl.now() - t0).ns, 1'000'000); // 48 frames end to end, at 48 kHz
  CHECK_EQ(f.ctl.counters().silence_frames, 0u);
}

TEST_CASE("i2s: gaps are counted: underruns with their silence, overruns with drops") {
  fixture f;
  auto p = f.ctl.open({});
  REQUIRE(p.has_value());
  i2s::completion c;
  CHECK(f.run(write(*p, frames16(f, 2), c)));
  f.pass(5);
  CHECK(f.run(write(*p, frames16(f, 2), c)));
  CHECK(c.discontinuity);
  CHECK_EQ(f.ctl.counters().underruns, 1u);
  CHECK_EQ(f.ctl.counters().silence_frames, 5u);
  CHECK_EQ(f.far.silence_frames, 5u);
  CHECK_EQ(f.ctl.counters().frames_played, 4u);
}

TEST_CASE("i2s: a cancel mid-buffer stops at a frame; the next buffer follows at once") {
  fixture f;
  auto p = f.ctl.open({});
  REQUIRE(p.has_value());
  io::cancel_source src;
  i2s::completion a, b;
  done_hook ha, hb;
  start_detached(write(*p, frames16(f, 8), a, src.token()), &ha);
  start_detached(write(*p, frames16(f, 2, 100), b), &hb);
  f.ctl.poll(); // the first is playing
  f.pass(3);
  src.request_cancel();
  CHECK(!ha.done);
  f.ctl.poll();
  REQUIRE(ha.done);
  CHECK_EQ(a.status.error(), error::canceled);
  CHECK_EQ(a.transferred, 3u * 4);
  settle(f.ctl);
  REQUIRE(hb.done);
  CHECK(b.status.has_value());
  CHECK(!b.discontinuity);
  CHECK(f.far.heard({1, 2, 3, 4, 5, 6, 100, 101, 102, 103}));
}

TEST_CASE("i2s: closing the port stops what is pending; poll completes it") {
  fixture f;
  i2s::completion a;
  done_hook h;
  {
    auto p = f.ctl.open({});
    REQUIRE(p.has_value());
    start_detached(write(*p, frames16(f, 4), a), &h);
    f.ctl.poll();
  } // the port goes: the stream stops
  CHECK(!h.done); // not from inside the destructor
  f.ctl.poll();
  REQUIRE(h.done);
  CHECK_EQ(a.status.error(), error::stopped);
  CHECK(!a.buffer.empty());
  CHECK(f.ctl.open({}).has_value());
}

TEST_CASE("i2s: an abandoned write is canceled and keeps its buffer until it ends") {
  fixture f;
  auto p = f.ctl.open({});
  REQUIRE(p.has_value());
  const auto free_before = f.pool.available();
  {
    i2s::completion c;
    auto t = write(*p, frames16(f, 8), c);
    t.handle().resume();
    f.ctl.poll(); // playing
    f.pass(3);
  } // the task goes: the write is canceled, its slot and lease abandoned
  CHECK_EQ(f.pool.available(), free_before - 1);
  CHECK_EQ(f.ctl.table_stats().abandoned, 1u);
  settle(f.ctl);
  CHECK_EQ(f.ctl.in_flight(), 0u);
  CHECK_EQ(f.pool.available(), free_before);
  CHECK_EQ(f.ctl.counters().frames_played, 3u); // stopped at a frame boundary
}

TEST_CASE("i2s: a full queue refuses at once with no_buffer_space") {
  struct small {
    fixed_buffer_pool<64, 4> pool;
    i2s::sim::controller<2> ctl;
  } s;
  auto p = s.ctl.open({});
  REQUIRE(p.has_value());
  auto one = [&] {
    lease l = s.pool.try_acquire();
    l.append(4);
    return l;
  };
  i2s::completion c1, c2, c3;
  done_hook h3;
  start_detached(write(*p, one(), c1));
  start_detached(write(*p, one(), c2));
  start_detached(write(*p, one(), c3), &h3);
  CHECK(h3.done);
  CHECK_EQ(c3.status.error(), error::no_buffer_space);
  c3.buffer.reset();
  settle(s.ctl);
  CHECK(c1.status.has_value());
  CHECK(c2.status.has_value());
}

TEST_CASE("i2s: in the target role with no clock, operations time out at the bound") {
  i2s::sim::options o;
  o.bound = time::milliseconds(2);
  fixture f(o);
  f.ctl.no_clock = true;
  i2s::stream_config c;
  c.role = i2s::role::target;
  auto p = f.ctl.open(c);
  REQUIRE(p.has_value());
  i2s::completion done;
  CHECK(f.run(write(*p, frames16(f, 1), done)));
  CHECK_EQ(done.status.error(), error::timeout);
  CHECK_EQ(done.transferred, 0u);
  f.ctl.no_clock = false;
  CHECK(f.run(write(*p, frames16(f, 1), done)));
  CHECK(done.status.has_value());
}

TEST_CASE("i2s: sample helpers sign-extend and mask") {
  std::array<std::byte, 8> b{};
  i2s::store_sample(b, 0, 24, -1);
  CHECK(b[3] == std::byte{0xff});
  CHECK_EQ(i2s::load_sample(b, 0, 24), -1);
  i2s::store_sample(b, 1, 24, 0x00ffffff); // 24 bits of ones: -1 as a 24-bit sample
  CHECK_EQ(i2s::load_sample(b, 1, 24), -1);
  i2s::store_sample(b, 0, 32, INT32_MIN);
  CHECK_EQ(i2s::load_sample(b, 0, 32), INT32_MIN);
  i2s::store_sample(b, 0, 12, 2047);
  CHECK_EQ(i2s::load_sample(b, 0, 12), 2047);
  static_assert(i2s::frame_bytes({.channels = 4, .sample_bits = 24}) == 16);
}

TEST_CASE("i2s: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(error::canceled, error::timed_out), "");
}
