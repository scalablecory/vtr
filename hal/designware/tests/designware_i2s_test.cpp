// designware I2S: the DW_apb_i2s controller against decision 0088's I²S contract over the
// register model (vtr/designware/testing/i2s_model.hpp), polled and interrupt-driven; and what
// the contract does not reach: the build read from COMP_PARAM, open's refusals, CCR and WLEN
// for each width, 24- and 32-bit samples, streams longer than the FIFO, underrun and overrun
// (counted, and not reported when the next operation follows at once), RXFO while a read
// fills, cancel of a playing write and a filling read, stop, the target role with and
// without a clock, TXFO, a dropped link, the interrupt mask and a full queue.
#include <array>
#include <cstdio>
#include <limits>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/designware/i2s.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/i2s_model.hpp>
#include <vtr/i2s/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using designware::testing::done_hook;
using designware::testing::drive;
using designware::testing::i2s_model;
using designware::testing::run_stats;
using designware::testing::settle_once;
using i2s::error;

namespace {

constexpr auto no_error = static_cast<error>(0xff);
constexpr std::uint32_t clock_16 = 1'536'000; // 48 kHz of 16-bit slots
constexpr std::uint32_t clock_32 = 3'072'000; // 48 kHz of 32-bit slots

using model_bus = i2s_model::bus;
using vclock = designware::testing::vclock;
using ctl_t = designware::i2s_controller<model_bus, vclock>;
using port_t = ctl_t::port;
static_assert(i2s::controller<ctl_t>);

// A far end that keeps more than the contract's wire: every sample played, the silence, and
// counting samples sent.
class listener final : public i2s::sim::sink, public i2s::sim::source {
public:
  void frame(std::span<const std::int32_t> samples) noexcept override {
    for (std::int32_t v : samples)
      if (count < played.size())
        played[count++] = v;
    ++frames;
  }
  void silence(std::uint64_t frames_of_silence) noexcept override {
    silence_frames += frames_of_silence;
  }
  void frame(std::span<std::int32_t> samples) noexcept override {
    for (auto& v : samples)
      v = next++;
    ++sent;
  }
  std::array<std::int32_t, 1024> played{};
  std::size_t count = 0;
  std::uint64_t frames = 0, silence_frames = 0, sent = 0;
  std::int32_t next = 1;
};

struct fixture {
  explicit fixture(bool irqs = false, const i2s_model::options& o = {},
                   std::uint32_t clock_hz = clock_16)
      : model(o), interrupts(irqs),
        ctl(model_bus(model), model.clock,
            designware::i2s_config{.clock_hz = clock_hz, .interrupts = irqs}) {
    model.connect(&far, &far);
    started = ctl.start().has_value();
  }
  fixed_buffer_pool<512, 16> pool;
  i2s::testing::wire far;
  listener ear;
  i2s_model model;
  bool interrupts;
  ctl_t ctl;
  bool started = false;
  run_stats last{};

  // The contract's fixture.
  using controller_type = ctl_t;
  ctl_t& controller() { return ctl; }
  i2s::testing::wire& far_end() { return far; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, model, std::move(t), interrupts, &last); }
  void pass(std::uint32_t frames) {
    model.advance_to(model.clock.at + model.frame_time() * static_cast<std::int64_t>(frames));
  }
  void inject(error e) {
    if (e == error::timeout)
      model.stall = true;
    else
      model.txfo_next = true;
  }

  void listen() { model.connect(&ear, &ear); }
  // Runs until `done()` (or nothing is left to happen); true if done() came.
  template <class P>
  bool run_until(P done, int max_steps = 400000) {
    for (int i = 0; i < max_steps; ++i) {
      if (done())
        return true;
      if (!settle_once(ctl, model, interrupts, last))
        break;
    }
    return done();
  }
};

void run_contract(bool interrupts) {
  for (const char* name : i2s::testing::case_names) {
    fixture f(interrupts);
    REQUIRE(f.started);
    const auto r = i2s::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  i2s contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.model.violations(), 0u);
  }
}

i2s::stream_config stereo(std::uint8_t bits = 16, std::uint8_t slot = 0) {
  i2s::stream_config c;
  c.sample_bits = bits;
  c.slot_bits = slot;
  return c;
}

// `frames` 16-bit frames whose samples count up from `first`.
lease frames16(fixture& f, std::uint32_t frames, std::int32_t first = 1) {
  lease buf = f.buffer();
  auto s = buf.append(4 * frames);
  for (std::uint32_t i = 0; i < 2 * frames; ++i)
    i2s::store_sample(s, i, 16, first + static_cast<std::int32_t>(i));
  return buf;
}

task<void> write_into(port_t& p, lease buf, i2s::completion& out, io::cancel_token cancel = {}) {
  out = co_await p.write(std::move(buf), cancel);
}
task<void> read_into(port_t& p, lease buf, std::uint32_t frames, i2s::completion& out,
                     io::cancel_token cancel = {}) {
  out = co_await p.read(std::move(buf), frames, cancel);
}
error err(const i2s::completion& c) { return c.status.error_or(no_error); }

} // namespace

TEST_CASE("designware i2s: the controller passes the I2S contract, polled") { run_contract(false); }
TEST_CASE("designware i2s: the controller passes the I2S contract, interrupt-driven") {
  run_contract(true);
}

TEST_CASE("designware i2s: start reads the build and refuses a block it cannot drive") {
  fixture f;
  REQUIRE(f.started);
  CHECK_EQ(f.ctl.build().fifo_depth, 16u);
  CHECK(f.ctl.build().master && f.ctl.build().tx && f.ctl.build().rx);
  CHECK_EQ(f.ctl.build().tx_bits, 32u);
  CHECK_EQ(f.ctl.build().rx_bits, 32u);
  CHECK_EQ(f.model.imr, designware::i2s_regs::int_all);
  CHECK_EQ(f.model.ier + f.model.iter + f.model.irer + f.model.cer, 0u);

  fixture small(false, {.depth_code = 1, .rx = false});
  REQUIRE(small.started);
  CHECK_EQ(small.ctl.build().fifo_depth, 4u);
  CHECK(!small.ctl.build().rx);
  CHECK_EQ(small.ctl.build().rx_bits, 0u);

  i2s_model::options none{.tx = false, .rx = false};
  i2s_model::options narrow_apb{.apb_code = 1};
  i2s_model::options narrow_words{.tx_size_code = 0};
  i2s_model::options narrow_rx{.rx_size_code = 0};
  for (const auto& o : {none, narrow_apb, narrow_words, narrow_rx}) {
    fixture bad(false, o);
    CHECK(!bad.started);
    CHECK_EQ(bad.ctl.open(stereo()).error(), error::fault);
  }
  fixture gone;
  gone.model.gone = true;
  CHECK_EQ(gone.ctl.start().error_or(no_error), error::fault);
  CHECK_EQ(gone.ctl.stats().gone, 1u);
  CHECK(!gone.ctl.started());
}

namespace {
task<void> both_ways(fixture& f, i2s::completion& wrote, i2s::completion& read) {
  auto p = f.ctl.open(stereo());
  if (!p)
    co_return;
  wrote = co_await p->write(frames16(f, 1));
  read = co_await p->read(f.buffer(), 1);
}
} // namespace

TEST_CASE("designware i2s: a direction the block was built without is unsupported") {
  fixture no_rx(false, {.rx = false});
  i2s::completion wrote, read;
  REQUIRE(no_rx.run(both_ways(no_rx, wrote, read)));
  CHECK_EQ(err(wrote), no_error);
  CHECK_EQ(err(read), error::unsupported);
  CHECK_EQ(read.buffer.capacity(), 512u); // the lease comes back
  fixture no_tx(false, {.tx = false});
  i2s::completion wrote2, read2;
  REQUIRE(no_tx.run(both_ways(no_tx, wrote2, read2)));
  CHECK_EQ(err(wrote2), error::unsupported);
  CHECK_EQ(err(read2), no_error);
}

TEST_CASE("designware i2s: open refuses what the block cannot do") {
  fixture f;
  REQUIRE(f.started);
  i2s::stream_config c = stereo();
  c.format = i2s::format::left_justified;
  CHECK_EQ(f.ctl.open(c).error(), error::unsupported);
  CHECK_EQ(f.ctl.open(stereo(20)).error(), error::unsupported);
  CHECK_EQ(f.ctl.open(stereo(16, 20)).error(), error::unsupported);
  c = stereo();
  c.role = i2s::role::target; // a master build drives the clocks
  CHECK_EQ(f.ctl.open(c).error(), error::unsupported);
  c = stereo();
  c.frame_rate = 44'100;
  CHECK_EQ(f.ctl.open(c).error(), error::unsupported);
  c.frame_rate = 48'300; // 6211 ppm off the clock's 48 kHz
  CHECK_EQ(f.ctl.open(c).error(), error::unsupported);
  c.frame_rate = 48'200; // 4149 ppm: within the default 5000
  {
    auto p = f.ctl.open(c);
    REQUIRE(p.has_value());
    CHECK_EQ(p->frame_rate(), 48'000u);
    CHECK_EQ(f.ctl.open(stereo()).error(), error::in_use);
  }
  c = stereo();
  c.channels = 1;
  CHECK_EQ(f.ctl.open(c).error(), error::invalid_argument);

  fixture no_clock(false, {}, 0);
  CHECK_EQ(no_clock.ctl.open(stereo()).error(), error::unsupported);
  fixture words16(false, {.tx_size_code = 1, .rx_size_code = 1}, clock_32);
  CHECK_EQ(words16.ctl.open(stereo(24, 32)).error(), error::unsupported);
  CHECK(words16.ctl.open(stereo(16, 32)).has_value());
  fixture slave(false, {.master = false});
  CHECK_EQ(slave.ctl.open(stereo()).error(), error::unsupported);
  i2s::stream_config target = stereo();
  target.role = i2s::role::target;
  CHECK(slave.ctl.open(target).has_value());

  i2s_model bare;
  model_bus bus(bare);
  ctl_t unstarted(bus, bare.clock, {.clock_hz = clock_16});
  CHECK_EQ(unstarted.open(stereo()).error(), error::fault);
  ctl_t bad_slack(bus, bare.clock, {.clock_hz = clock_16, .slack = time::milliseconds(-1)});
  CHECK_EQ(bad_slack.start().error_or(no_error), error::invalid_argument);
}

TEST_CASE("designware i2s: CCR and WLEN carry each sample and slot width") {
  struct row {
    std::uint8_t bits, slot;
    std::uint32_t clock_hz, ccr, wlen;
  };
  for (const row& r : {row{16, 0, clock_16, 0x00, 2}, row{16, 24, 2'304'000, 0x08, 2},
                       row{16, 32, clock_32, 0x10, 2}, row{24, 32, clock_32, 0x10, 4},
                       row{24, 0, 2'304'000, 0x08, 4}, row{32, 0, clock_32, 0x10, 5}}) {
    fixture f(false, {}, r.clock_hz);
    REQUIRE(f.started);
    auto p = f.ctl.open(stereo(r.bits, r.slot));
    REQUIRE(p.has_value());
    CHECK_EQ(p->frame_rate(), 48'000u);
    CHECK_EQ(f.model.ccr, r.ccr);
    CHECK_EQ(f.model.tcr, r.wlen);
    CHECK_EQ(f.model.rcr, r.wlen);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

namespace {
task<void> wide(fixture& f, std::uint8_t bits, std::array<std::int32_t, 4> out_samples,
                std::int32_t first_in, i2s::completion& played, i2s::completion& captured) {
  auto p = f.ctl.open(stereo(bits, 32));
  if (!p)
    co_return;
  lease buf = f.buffer();
  auto s = buf.append(16);
  for (std::uint32_t i = 0; i < 4; ++i)
    i2s::store_sample(s, i, bits, out_samples[i]);
  played = co_await p->write(std::move(buf));
  f.ear.next = first_in;
  captured = co_await p->read(f.buffer(), 2);
}
} // namespace

TEST_CASE("designware i2s: 24- and 32-bit samples play and capture whole") {
  constexpr std::int32_t min32 = std::numeric_limits<std::int32_t>::min();
  constexpr std::int32_t max32 = std::numeric_limits<std::int32_t>::max();
  for (bool irqs : {false, true}) {
    fixture f(irqs, {}, clock_32);
    f.listen();
    i2s::completion played, captured;
    REQUIRE(f.run(wide(f, 24, {-8'388'608, 8'388'607, 1, -1}, -3, played, captured)));
    CHECK_EQ(err(played), no_error);
    CHECK_EQ(played.transferred, 16u);
    CHECK_EQ(f.ear.count, 4u);
    REQUIRE(f.ear.count == 4u);
    CHECK_EQ(f.ear.played[0], -8'388'608);
    CHECK_EQ(f.ear.played[1], 8'388'607);
    CHECK_EQ(f.ear.played[3], -1);
    CHECK_EQ(err(captured), no_error);
    const auto in = captured.buffer.bytes();
    CHECK_EQ(in.size(), 16u);
    REQUIRE(in.size() == 16u);
    CHECK_EQ(i2s::load_sample(in, 0, 24), -3);
    CHECK_EQ(i2s::load_sample(in, 3, 24), 0);
    CHECK(in[3] == std::byte{0xff}); // sign-extended in storage

    fixture g(irqs, {}, clock_32);
    g.listen();
    i2s::completion played32, captured32;
    REQUIRE(g.run(wide(g, 32, {min32, max32, 0, -1}, min32 + 1, played32, captured32)));
    CHECK_EQ(g.ear.count, 4u);
    REQUIRE(g.ear.count == 4u);
    CHECK_EQ(g.ear.played[0], min32);
    CHECK_EQ(g.ear.played[1], max32);
    CHECK_EQ(err(captured32), no_error);
    CHECK_EQ(i2s::load_sample(captured32.buffer.bytes(), 0, 32), min32 + 1);
    CHECK_EQ(i2s::load_sample(captured32.buffer.bytes(), 1, 32), min32 + 2);
    CHECK_EQ(f.model.violations() + g.model.violations(), 0u);
  }
}

namespace {
task<void> two_long(fixture& f, i2s::completion& a, i2s::completion& b) {
  auto p = f.ctl.open(stereo());
  if (!p)
    co_return;
  co_await when_all(write_into(*p, frames16(f, 100, 1), a),
                    write_into(*p, frames16(f, 100, 201), b));
}
} // namespace

TEST_CASE("designware i2s: writes longer than the FIFO play in order with no gap") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    i2s::completion a, b;
    REQUIRE(f.run(two_long(f, a, b)));
    CHECK_EQ(err(a), no_error);
    CHECK_EQ(err(b), no_error);
    CHECK(!a.discontinuity && !b.discontinuity);
    CHECK_EQ(a.transferred, 400u);
    CHECK_EQ(f.ear.count, 400u);
    REQUIRE(f.ear.count == 400u);
    bool in_order = true;
    for (std::size_t i = 0; i < 400; ++i)
      in_order = in_order && f.ear.played[i] == static_cast<std::int32_t>(i + 1);
    CHECK(in_order);
    CHECK_EQ(f.ear.silence_frames, 0u);
    CHECK_EQ(f.ctl.in_flight(), 0u);
    CHECK_EQ(f.model.violations(), 0u);
    if (irqs) { // a poll per chunk or so, each woken by the line
      CHECK(f.last.irq_polls > 10);
      CHECK(f.last.polls < 120);
    }
  }
}

namespace {
struct dry_run {
  i2s::completion first, next, late;
  std::uint64_t silence_at_next = 99, underruns_at_next = 99;
};
task<void> dry(fixture& f, dry_run& out) {
  auto p = f.ctl.open(stereo());
  if (!p)
    co_return;
  out.first = co_await p->write(frames16(f, 2, 1));
  out.next = co_await p->write(frames16(f, 2, 5)); // from first's completion: no gap
  out.silence_at_next = f.ear.silence_frames;
  out.underruns_at_next = f.ctl.stats().underruns;
  f.pass(5);
  out.late = co_await p->write(frames16(f, 1, 9));
}
} // namespace

TEST_CASE(
    "designware i2s: a write after the FIFO ran dry says so; one from a completion does not") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    dry_run r;
    REQUIRE(f.run(dry(f, r)));
    CHECK_EQ(err(r.next), no_error);
    CHECK(!r.next.discontinuity);
    CHECK_EQ(r.silence_at_next, 0u);
    CHECK_EQ(r.underruns_at_next, 0u);
    CHECK_EQ(err(r.late), no_error);
    CHECK(r.late.discontinuity);
    CHECK_EQ(f.ctl.stats().underruns, 1u);
    CHECK(f.ear.silence_frames >= 4);
    CHECK_EQ(f.ear.count, 10u);
    REQUIRE(f.ear.count == 10u);
    CHECK_EQ(f.ear.played[8], 9);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

namespace {
struct gap_run {
  i2s::completion first, next, late;
};
task<void> gaps(fixture& f, gap_run& out) {
  auto p = f.ctl.open(stereo());
  if (!p)
    co_return;
  out.first = co_await p->read(f.buffer(), 2);
  out.next = co_await p->read(f.buffer(), 2); // from first's completion: no gap
  f.pass(8);                                  // fewer than the FIFO holds: no RXFO
  out.late = co_await p->read(f.buffer(), 2);
}
} // namespace

TEST_CASE(
    "designware i2s: a read after frames went unread says so; one from a completion does not") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    gap_run r;
    REQUIRE(f.run(gaps(f, r)));
    CHECK_EQ(err(r.first), no_error);
    CHECK_EQ(err(r.next), no_error);
    CHECK(!r.first.discontinuity && !r.next.discontinuity);
    CHECK_EQ(i2s::load_sample(r.first.buffer.bytes(), 0, 16), 1);
    CHECK_EQ(i2s::load_sample(r.next.buffer.bytes(), 0, 16), 5); // the frame after first's last
    CHECK_EQ(err(r.late), no_error);
    CHECK(r.late.discontinuity);
    CHECK_EQ(f.ctl.stats().overruns, 1u);
    CHECK_EQ(f.model.dropped_frames, 0u); // the driver flushed them, not the FIFO
    CHECK(i2s::load_sample(r.late.buffer.bytes(), 0, 16) >= 9 + 2 * 7);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

namespace {
// Polled with poll() only at next_due(): what a loop without the model's events does.
template <class P>
bool run_at_next_due(fixture& f, P done, int max_steps = 100000) {
  for (int i = 0; i < max_steps && !done(); ++i) {
    const time::instant due = f.ctl.next_due();
    if (due == time::instant::max())
      break;
    if (due > f.model.clock.at)
      f.model.advance_to(due);
    f.ctl.poll();
  }
  return done();
}
} // namespace

TEST_CASE("designware i2s: polled at next_due() alone, the FIFOs neither run dry nor overflow") {
  fixture f;
  f.listen();
  auto p = f.ctl.open(stereo());
  REQUIRE(p.has_value());
  i2s::completion a, b, r;
  done_hook ha, hb, hr;
  // The writes end after 60 frames; the read's last 40 come with no write to poll for.
  start_detached(write_into(*p, frames16(f, 30, 1), a), &ha);
  start_detached(write_into(*p, frames16(f, 30, 61), b), &hb);
  start_detached(read_into(*p, f.buffer(), 100, r), &hr);
  std::uint64_t silence_by_b = 99; // the silence heard when the last write completed
  REQUIRE(run_at_next_due(f, [&] {
    if (hb.done && silence_by_b == 99)
      silence_by_b = f.ear.silence_frames;
    return ha.done && hb.done && hr.done;
  }));
  CHECK_EQ(err(a), no_error);
  CHECK_EQ(err(b), no_error);
  CHECK(!b.discontinuity);
  CHECK_EQ(f.ear.frames, 60u);
  CHECK_EQ(silence_by_b, 0u);
  CHECK_EQ(err(r), no_error);
  CHECK(!r.discontinuity);
  CHECK_EQ(r.transferred, 400u); // every frame, none lost to an overflow
  CHECK_EQ(i2s::load_sample(r.buffer.bytes(), 199, 16), 200);
  CHECK_EQ(f.ctl.stats().overruns + f.ctl.stats().underruns, 0u);
  CHECK_EQ(f.model.violations(), 0u);
}

TEST_CASE("designware i2s: polled at next_due() alone, writes with no read play with no gap") {
  fixture f;
  f.listen();
  auto p = f.ctl.open(stereo());
  REQUIRE(p.has_value());
  i2s::completion a, b;
  done_hook ha, hb;
  start_detached(write_into(*p, frames16(f, 100, 1), a), &ha);
  start_detached(write_into(*p, frames16(f, 100, 201), b), &hb);
  REQUIRE(run_at_next_due(f, [&] { return ha.done && hb.done; }));
  CHECK_EQ(err(a), no_error);
  CHECK_EQ(err(b), no_error);
  CHECK(!b.discontinuity);
  CHECK_EQ(f.ear.frames, 200u);
  CHECK_EQ(f.ear.silence_frames, 0u);
  CHECK_EQ(f.ctl.stats().underruns, 0u);
  CHECK_EQ(f.model.violations(), 0u);
}

TEST_CASE("designware i2s: RXFO while a read fills is flushed, counted and reported in it") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    auto p = f.ctl.open(stereo());
    REQUIRE(p.has_value());
    i2s::completion c;
    c.status = std::unexpected(no_error);
    done_hook hook;
    start_detached(read_into(*p, f.buffer(), 40, c), &hook);
    f.ctl.poll(); // the read starts capture
    f.pass(20);   // no poll: the FIFO overflows
    CHECK(f.model.dropped_frames > 0);
    REQUIRE(f.run_until([&] { return hook.done; }));
    CHECK_EQ(err(c), no_error);
    CHECK(c.discontinuity);
    CHECK_EQ(c.transferred, 160u);
    CHECK_EQ(f.ctl.stats().overruns, 1u);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

TEST_CASE("designware i2s: a cancel stops a playing write at a frame and the next plays on") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    auto p = f.ctl.open(stereo());
    REQUIRE(p.has_value());
    io::cancel_source src;
    i2s::completion a, b;
    done_hook ha, hb;
    start_detached(write_into(*p, frames16(f, 60, 1), a, src.token()), &ha);
    start_detached(write_into(*p, frames16(f, 4, 1001), b), &hb);
    REQUIRE(f.run_until([&] { return f.ear.frames >= 20; }));
    src.request_cancel();
    REQUIRE(f.run_until([&] { return ha.done && hb.done; }));
    CHECK_EQ(err(a), error::canceled);
    CHECK(a.transferred > 80 && a.transferred < 240);
    CHECK_EQ(a.transferred % 4, 0u);
    CHECK_EQ(err(b), no_error);
    CHECK(!b.discontinuity);
    const std::size_t cut = a.transferred / 2;
    CHECK_EQ(f.ear.count, cut + 8);
    REQUIRE(f.ear.count == cut + 8);
    CHECK_EQ(f.ear.played[cut - 1], static_cast<std::int32_t>(cut));
    CHECK_EQ(f.ear.played[cut], 1001);
    CHECK_EQ(f.ear.silence_frames, 0u);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

TEST_CASE("designware i2s: a cancel ends a filling read with its frames and the next goes on") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    auto p = f.ctl.open(stereo());
    REQUIRE(p.has_value());
    io::cancel_source src;
    i2s::completion a, b;
    done_hook ha, hb;
    start_detached(read_into(*p, f.buffer(), 60, a, src.token()), &ha);
    start_detached(read_into(*p, f.buffer(), 2, b), &hb);
    REQUIRE(f.run_until([&] { return f.ear.sent >= 20; }));
    src.request_cancel();
    REQUIRE(f.run_until([&] { return ha.done && hb.done; }));
    CHECK_EQ(err(a), error::canceled);
    CHECK(a.transferred > 0 && a.transferred < 240);
    CHECK_EQ(a.transferred % 4, 0u);
    CHECK_EQ(a.buffer.size(), a.transferred);
    const std::uint32_t samples = a.transferred / 2;
    CHECK_EQ(i2s::load_sample(a.buffer.bytes(), samples - 1, 16),
             static_cast<std::int32_t>(samples));
    CHECK_EQ(err(b), no_error);
    CHECK(!b.discontinuity);
    CHECK_EQ(i2s::load_sample(b.buffer.bytes(), 0, 16), static_cast<std::int32_t>(samples + 1));
    CHECK_EQ(f.model.violations(), 0u);
  }
}

TEST_CASE("designware i2s: stop ends the stream at once and the next write starts afresh") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    auto p = f.ctl.open(stereo());
    REQUIRE(p.has_value());
    i2s::completion a, r, b;
    done_hook ha, hr;
    start_detached(write_into(*p, frames16(f, 60, 1), a), &ha);
    start_detached(read_into(*p, f.buffer(), 60, r), &hr);
    REQUIRE(f.run_until([&] { return f.ear.frames >= 20; }));
    p->stop();
    CHECK(!f.model.clock_running());
    CHECK_EQ(f.model.ier + f.model.iter + f.model.irer + f.model.cer, 0u);
    CHECK_EQ(f.model.tx_level() + f.model.rx_level(), 0u);
    const std::uint64_t heard = f.ear.frames;
    REQUIRE(f.run_until([&] { return ha.done && hr.done; }));
    CHECK_EQ(err(a), error::stopped);
    CHECK(a.transferred > 0 && a.transferred <= 4 * heard);
    CHECK_EQ(err(r), error::stopped);
    CHECK(r.transferred > 0 && r.transferred == r.buffer.size());
    CHECK_EQ(f.ear.frames, heard);
    REQUIRE(f.run(write_into(*p, frames16(f, 2, 7), b)));
    CHECK_EQ(err(b), no_error);
    CHECK(!b.discontinuity);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

namespace {
struct target_run {
  i2s::completion w1, r1, w2, r2;
  time::duration write_wait{}, read_wait{};
};
task<void> target_stream(fixture& f, target_run& out) {
  i2s::stream_config c = stereo();
  c.role = i2s::role::target;
  auto p = f.ctl.open(c);
  if (!p)
    co_return;
  time::instant t0 = f.model.clock.at;
  out.w1 = co_await p->write(frames16(f, 1));
  out.write_wait = f.model.clock.at - t0;
  t0 = f.model.clock.at;
  out.r1 = co_await p->read(f.buffer(), 1);
  out.read_wait = f.model.clock.at - t0;
  f.model.set_far_rate(48'000);
  out.w2 = co_await p->write(frames16(f, 2, 3));
  out.r2 = co_await p->read(f.buffer(), 2);
}
} // namespace

TEST_CASE("designware i2s: in the target role with no clock, writes and reads time out") {
  for (bool irqs : {false, true}) {
    fixture f(irqs, {.master = false});
    f.listen();
    target_run r;
    REQUIRE(f.run(target_stream(f, r)));
    CHECK_EQ(err(r.w1), error::timeout);
    CHECK_EQ(r.w1.transferred, 0u);
    CHECK_EQ(err(r.r1), error::timeout);
    CHECK_EQ(r.r1.transferred, 0u);
    // The bound: the FIFO's frames and a chunk's at 48 kHz, plus the 10 ms slack.
    CHECK(r.write_wait >= time::milliseconds(10) && r.write_wait < time::milliseconds(11));
    CHECK(r.read_wait >= time::milliseconds(10) && r.read_wait < time::milliseconds(11));
    CHECK_EQ(f.ctl.stats().timeouts, 2u);
    CHECK_EQ(f.model.cer, 0u); // a slave build never drives the clock
    // The far end's clock comes: the stream starts afresh, after a gap.
    CHECK_EQ(err(r.w2), no_error);
    CHECK(r.w2.discontinuity);
    CHECK_EQ(err(r.r2), no_error);
    CHECK(r.r2.discontinuity);
    CHECK_EQ(f.ear.count, 4u);
    REQUIRE(f.ear.count == 4u);
    CHECK_EQ(f.ear.played[0], 3);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

namespace {
task<void> txfo_then_ok(fixture& f, i2s::completion& bad, i2s::completion& read,
                        i2s::completion& good) {
  auto p = f.ctl.open(stereo());
  if (!p)
    co_return;
  f.model.txfo_next = true;
  co_await when_all(write_into(*p, frames16(f, 30), bad), read_into(*p, f.buffer(), 30, read));
  good = co_await p->write(frames16(f, 2));
}
} // namespace

TEST_CASE("designware i2s: TXFO is fault for writes while reads go on") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    i2s::completion bad, read, good;
    REQUIRE(f.run(txfo_then_ok(f, bad, read, good)));
    CHECK_EQ(err(bad), error::fault);
    CHECK_EQ(bad.buffer.size(), 120u);
    CHECK_EQ(f.ctl.stats().faults, 1u);
    CHECK_EQ(err(read), no_error);
    CHECK(!read.discontinuity);
    CHECK_EQ(err(good), no_error);
    CHECK(good.discontinuity);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

TEST_CASE("designware i2s: a dropped link is fault for both directions") {
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    auto p = f.ctl.open(stereo());
    REQUIRE(p.has_value());
    i2s::completion a, r, b;
    done_hook ha, hr;
    start_detached(write_into(*p, frames16(f, 60), a), &ha);
    start_detached(read_into(*p, f.buffer(), 60, r), &hr);
    REQUIRE(f.run_until([&] { return f.ear.frames >= 10; }));
    f.model.gone = true;
    if (irqs)
      f.ctl.poll(); // the line would not tell: an all-ones read is what poll() finds
    REQUIRE(f.run_until([&] { return ha.done && hr.done; }));
    CHECK_EQ(err(a), error::fault);
    CHECK_EQ(err(r), error::fault);
    CHECK(f.ctl.stats().gone >= 1);
    f.model.gone = false;
    CHECK(!f.model.clock_running());
    REQUIRE(f.run(write_into(*p, frames16(f, 2), b)));
    CHECK_EQ(err(b), no_error);
    CHECK(b.discontinuity);
  }
}

TEST_CASE("designware i2s: the interrupt mask follows the stream; polled, it stays masked") {
  using namespace designware::i2s_regs;
  for (bool irqs : {false, true}) {
    fixture f(irqs);
    f.listen();
    std::uint32_t unmasked = 0;
    {
      auto p = f.ctl.open(stereo());
      REQUIRE(p.has_value());
      i2s::completion a, r;
      done_hook ha, hr;
      start_detached(write_into(*p, frames16(f, 40), a), &ha);
      start_detached(read_into(*p, f.buffer(), 20, r), &hr);
      REQUIRE(f.run_until([&] {
        unmasked |= ~f.model.imr & int_all;
        return ha.done && hr.done;
      }));
      CHECK_EQ(err(a), no_error);
      CHECK_EQ(err(r), no_error);
      f.ctl.poll();
      // Idle but open: the transmitter runs dry, so only TXFO stays unmasked.
      CHECK_EQ(f.model.imr, irqs ? int_all & ~int_txfo : int_all);
    }
    CHECK_EQ(f.model.imr, int_all); // closed
    CHECK_EQ(unmasked, irqs ? int_all : 0u);
    if (!irqs)
      CHECK_EQ(f.model.imr_writes, 1u); // start's
  }
}

namespace {
task<void> overfill(fixture& f, std::array<i2s::completion, ctl_t::queue_depth + 1>& out) {
  auto p = f.ctl.open(stereo());
  if (!p)
    co_return;
  co_await when_all(write_into(*p, frames16(f, 1), out[0]), write_into(*p, frames16(f, 1), out[1]),
                    write_into(*p, frames16(f, 1), out[2]), write_into(*p, frames16(f, 1), out[3]),
                    write_into(*p, frames16(f, 1), out[4]), write_into(*p, frames16(f, 1), out[5]),
                    write_into(*p, frames16(f, 1), out[6]), write_into(*p, frames16(f, 1), out[7]),
                    write_into(*p, frames16(f, 1), out[8]));
}
} // namespace

TEST_CASE("designware i2s: a full queue is no_buffer_space at once") {
  static_assert(ctl_t::queue_depth == 8);
  fixture f;
  std::array<i2s::completion, ctl_t::queue_depth + 1> out{};
  REQUIRE(f.run(overfill(f, out)));
  for (std::size_t i = 0; i < ctl_t::queue_depth; ++i)
    CHECK_EQ(err(out[i]), no_error);
  CHECK_EQ(err(out[8]), error::no_buffer_space);
  CHECK_EQ(out[8].buffer.size(), 4u);
}
