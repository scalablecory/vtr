// bcm2835 PCM: the controller against decision 0088's I²S contract over the register model
// (pcm_model.hpp), and what the contract does not reach: the registers of each format, open's
// refusals and the clock's rate, who owns the generator, streams longer than the FIFO in both
// directions with poll() as late as service_slack() allows, a gap when it is later still,
// that channels keep their places after a gap at any phase and with slow register accesses,
// cancel, stop, no bit clock, a generator that does not stop, the FIFO's measured depth.
#include "thrown_by.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>
#include <vtr/bcm2835/pcm.hpp>
#include <vtr/bcm2835/testing/bus_drive.hpp>
#include <vtr/bcm2835/testing/pcm_model.hpp>
#include <vtr/bcm2835/testing/routed_bus.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/i2s/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::testing::cprman_model;
using bcm2835::testing::done_hook;
using bcm2835::testing::drive;
using bcm2835::testing::pcm_model;
using bcm2835::testing::settle_once;
using bcm2835::testing::thrown_by;
using i2s::error;
namespace regs_of = bcm2835::pcm_regs;

namespace {

constexpr auto no_error = static_cast<error>(0xff);
using routed_bus = bcm2835::testing::routed_bus<pcm_model::space>;
using pcm_t = bcm2835::pcm_controller<routed_bus, bcm2835::testing::vclock>;
using port_t = pcm_t::port;
static_assert(i2s::controller<pcm_t>);

error err(const i2s::completion& c) { return c.status ? no_error : c.status.error(); }

// Hears every frame and sends samples that count up from 1.
class listener final : public i2s::sim::sink, public i2s::sim::source {
public:
  void frame(std::span<const std::int32_t> samples) noexcept override {
    for (const std::int32_t v : samples)
      played.push_back(v);
    ++frames;
  }
  void silence(std::uint64_t count) noexcept override { silent += count; }
  void frame(std::span<std::int32_t> samples) noexcept override {
    for (auto& v : samples)
      v = next++;
    ++sent;
  }
  std::vector<std::int32_t> played;
  std::uint64_t frames = 0, silent = 0, sent = 0;
  std::int32_t next = 1;
};

template <class Far>
struct fixture {
  using controller_type = pcm_t;
  fixed_buffer_pool<4096, 16> pool;
  Far far;
  cprman_model clock_regs;
  pcm_model regs{clock_regs, far, far};
  bcm2835::cprman<routed_bus> clk{routed_bus(clock_regs), 19'200'000};
  pcm_t pcm{routed_bus(regs.window), clk, regs.clock};

  pcm_t& controller() { return pcm; }
  Far& far_end() { return far; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(pcm, regs, std::move(t)); }
  time::instant now() { return regs.clock.t; }
  void pass(std::uint32_t frames) { regs.advance_to(now() + pcm.frames_time(frames)); }
  // Polls at next_due(), or `late` after it, until `done()`; false when nothing is due.
  template <class P>
  bool run_until(P done, time::duration late = {}) {
    for (int i = 0; i < 100'000 && !done(); ++i) {
      if (pcm.poll())
        continue;
      const time::instant due = pcm.next_due();
      if (due == time::instant::max())
        break;
      regs.advance_to((due > now() ? due : now()) + late);
    }
    return done();
  }
};
using ear_fixture = fixture<listener>;

i2s::stream_config stream(std::uint8_t bits, std::uint8_t slot = 0, std::uint8_t channels = 2,
                          i2s::format format = i2s::format::i2s) {
  i2s::stream_config c;
  c.sample_bits = bits;
  c.slot_bits = slot;
  c.channels = channels;
  c.format = format;
  return c;
}

// `frames` frames whose samples count up from `first`.
template <class F>
lease samples(F& f, const i2s::stream_config& c, std::uint32_t frames, std::int32_t first = 1) {
  lease out = f.buffer();
  const auto bytes = out.append(frames * i2s::frame_bytes(c));
  for (std::uint32_t i = 0; i < frames * c.channels; ++i)
    i2s::store_sample(bytes, i, c.sample_bits, first + static_cast<std::int32_t>(i));
  return out;
}
task<void> write_into(port_t& p, lease data, i2s::completion& out, io::cancel_token cancel = {}) {
  out = co_await p.write(std::move(data), cancel);
}
task<void> read_into(port_t& p, lease space, std::uint32_t frames, i2s::completion& out,
                     io::cancel_token cancel = {}) {
  out = co_await p.read(std::move(space), frames, cancel);
}
task<void> when_all_done(task<void> a, task<void> b) {
  co_await when_all(std::move(a), std::move(b));
}
bool counts_up(const std::vector<std::int32_t>& v, std::int32_t first = 1) {
  for (const std::int32_t each : v)
    if (each != first++)
      return false;
  return true;
}
// Whether every frame heard is silent or holds an odd sample and its successor: the channels
// never changed places, and no frame mixes two.
bool in_pairs(const std::vector<std::int32_t>& v) {
  for (std::size_t i = 0; i + 1 < v.size(); i += 2)
    if (!(v[i] == 0 && v[i + 1] == 0) && (v[i] % 2 != 1 || v[i + 1] != v[i] + 1))
      return false;
  return v.size() % 2 == 0;
}

} // namespace

TEST_CASE("bcm2835 pcm: it passes the I2S contract") {
  for (const char* name : i2s::testing::case_names) {
    fixture<i2s::testing::wire> f;
    const auto r = i2s::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  i2s contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.regs.violations, 0u);
    CHECK_EQ(f.regs.window.faults() + f.clock_regs.s.faults(), 0u);
    CHECK_EQ(f.clock_regs.violations, 0u);
  }
}

TEST_CASE("bcm2835 pcm: each format's frame, sync and channel positions as 8.8 encodes them") {
  using i2s::format;
  struct cell {
    i2s::stream_config config;
    std::uint32_t mode, channels, words;
  };
  auto target = stream(16);
  target.role = i2s::role::target;
  // MODE: FTXP|FRXP 0x3000000, CLKM 0x800000, CLKI 0x400000, FSM 0x200000, FSI 0x100000,
  // FLEN << 10, FSLEN. A channel: WEX 0x8000, EN 0x4000, POS << 4, WID.
  const cell cells[] = {
      {stream(16), 0x3500000u | 31u << 10 | 16, 0x4018'4118u, 1},
      {target, 0x3f00000u | 31u << 10 | 16, 0x4018'4118u, 1},
      {stream(24, 32), 0x500000u | 63u << 10 | 32, 0xc010'c210u, 2},
      {stream(32), 0x500000u | 63u << 10 | 32, 0xc018'c218u, 2},
      {stream(24, 32, 2, format::left_justified), 0x400000u | 63u << 10 | 32, 0xc000'c200u, 2},
      {stream(24, 32, 2, format::right_justified), 0x400000u | 63u << 10 | 32, 0xc080'c280u, 2},
      {stream(8, 0, 1, format::dsp_a), 0x400000u | 7u << 10 | 1, 0x4010'0000u, 1},
      {stream(8, 16, 2, format::dsp_b), 0x400000u | 31u << 10 | 1, 0x4000'4100u, 2},
  };
  for (const cell& c : cells) {
    const auto got = bcm2835::pcm_layout(c.config);
    CHECK_EQ(got.mode, c.mode);
    CHECK_EQ(got.channels, c.channels);
    CHECK_EQ(got.frame_words, c.words);
  }
}

TEST_CASE("bcm2835 pcm: open refuses what the block or its clock cannot do") {
  ear_fixture f;
  CHECK(f.pcm.open(stream(16, 0, 4, i2s::format::dsp_a)).error() == error::unsupported);
  auto fast = stream(32);
  fast.frame_rate = 800'000; // a 51.2 MHz bit clock, past MASH's 25 MHz
  CHECK(f.pcm.open(fast).error() == error::unsupported);
  auto slow = stream(8, 0, 1, i2s::format::dsp_a);
  slow.frame_rate = 1'000; // 8 kHz: no divisor of PLLD is as large
  CHECK(f.pcm.open(slow).error() == error::unsupported);
  CHECK(!f.clk.state(bcm2835::clocks::pcm).enabled);
  // Every audio rate is reached within a part in a million or so.
  for (const std::uint32_t rate : {8'000u, 11'025u, 16'000u, 22'050u, 32'000u, 44'100u, 48'000u,
                                   88'200u, 96'000u, 176'400u, 192'000u}) {
    auto c = stream(24, 32);
    c.frame_rate = rate;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    CHECK_EQ(p->frame_rate(), rate);
  }
  // Without MASH the crystal is far from 48 kHz.
  pcm_t coarse(routed_bus(f.regs.window), f.clk, f.regs.clock,
               {.source = bcm2835::clock_source::osc, .mash = 0});
  CHECK(coarse.open(stream(16)).error() == error::unsupported);
}

TEST_CASE("bcm2835 pcm: the generator is taken stopped and given back stopped") {
  ear_fixture f;
  const auto& gen = bcm2835::clocks::pcm;
  const routed_bus bus(f.regs.window);
  CHECK(thrown_by<vtr::invalid_argument>([&] { pcm_t(bus, f.clk, f.regs.clock, {.mash = 4}); }) ==
        bcm2835::error::bad_config);
  CHECK(thrown_by<vtr::invalid_argument>([&] {
          pcm_t(bus, f.clk, f.regs.clock, {.slack = time::nanoseconds(-1)});
        }) == bcm2835::error::bad_config);
  {
    auto p = f.pcm.open(stream(16));
    REQUIRE(p.has_value());
    CHECK(!f.clk.state(gen).enabled); // opening writes nothing
    i2s::completion c;
    REQUIRE(f.run(write_into(*p, samples(f, stream(16), 2), c)));
    CHECK(f.clk.state(gen).enabled);
    CHECK(thrown_by<vtr::state_conflict>([&] { pcm_t(bus, f.clk, f.regs.clock); }) ==
          bcm2835::error::in_use);
  }
  CHECK(!f.clk.state(gen).enabled);
  CHECK_EQ(f.regs.cs, 0u);
  auto target = stream(16);
  target.role = i2s::role::target;
  f.regs.far_hz = 1'536'000;
  auto p = f.pcm.open(target);
  REQUIRE(p.has_value());
  i2s::completion c;
  REQUIRE(f.run(write_into(*p, samples(f, target, 2), c)));
  CHECK_EQ(err(c), no_error);
  CHECK(!f.clk.state(gen).enabled); // the far end's clock
}

TEST_CASE("bcm2835 pcm: long streams both ways have no gap with poll() service_slack() late") {
  const i2s::stream_config configs[] = {stream(16),
                                        stream(24, 32),
                                        stream(32),
                                        stream(8),
                                        stream(20, 32, 2, i2s::format::right_justified),
                                        stream(16, 0, 1, i2s::format::dsp_a)};
  for (const auto& c : configs)
    for (const bool late : {false, true}) {
      ear_fixture rig;
      if (c.sample_bits == 8)
        rig.far.next = -100; // 8 bits hold no more
      auto p = rig.pcm.open(c);
      REQUIRE(p.has_value());
      const std::uint32_t frames = c.sample_bits == 8 ? 40 : 200;
      const std::int32_t from = c.sample_bits == 8 ? -100 : 1;
      i2s::completion a, b, r;
      done_hook ha, hb, hr;
      start_detached(write_into(*p, samples(rig, c, frames, from), a), &ha);
      start_detached(
          write_into(*p, samples(rig, c, 10, from + static_cast<std::int32_t>(frames * c.channels)),
                     b),
          &hb);
      start_detached(read_into(*p, rig.buffer(), frames, r), &hr);
      std::uint64_t silent_by_b = 99;
      bool a_early = false, b_early = false, a_seen = false;
      REQUIRE(rig.run_until(
          [&] {
            if (ha.done && !a_seen) {
              a_seen = true;
              a_early = rig.far.frames < frames;
            }
            if (hb.done && silent_by_b == 99) {
              silent_by_b = rig.far.silent;
              b_early = rig.far.frames < frames + 10;
            }
            return ha.done && hb.done && hr.done;
          },
          late ? rig.pcm.service_slack() : time::duration{}));
      CHECK_EQ(err(a), no_error);
      CHECK_EQ(err(b), no_error);
      CHECK_EQ(err(r), no_error);
      CHECK(!a.discontinuity && !b.discontinuity && !r.discontinuity);
      CHECK(!a_early && !b_early); // a write completes when it has been played
      if (!late)
        CHECK_EQ(silent_by_b, 0u);
      CHECK_EQ(rig.far.played.size(), std::size_t{(frames + 10) * c.channels});
      CHECK(counts_up(rig.far.played, from));
      CHECK_EQ(r.transferred, frames * i2s::frame_bytes(c));
      bool captured = true;
      for (std::uint32_t i = 0; i < frames * c.channels; ++i)
        captured = captured && i2s::load_sample(r.buffer.bytes(), i, c.sample_bits) ==
                                   from + static_cast<std::int32_t>(i);
      CHECK(captured);
      CHECK_EQ(rig.pcm.stats().underruns + rig.pcm.stats().overruns, 0u);
      CHECK_EQ(rig.regs.violations, 0u);
      CHECK_EQ(rig.pcm.in_flight(), 0u);
    }
}

TEST_CASE("bcm2835 pcm: service_slack is the header's table") {
  ear_fixture f;
  for (const std::uint32_t rate : {48'000u, 96'000u, 192'000u}) {
    auto c = stream(16);
    c.frame_rate = rate;
    {
      auto p = f.pcm.open(c);
      REQUIRE(p.has_value());
      CHECK_EQ(f.pcm.service_slack().ns / 1'000, 979'166 / (rate / 48));
    }
    c.sample_bits = 24;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    CHECK_EQ(f.pcm.service_slack().ns / 1'000, 479'166 / (rate / 48));
  }
}

TEST_CASE("bcm2835 pcm: poll() later than that is a gap, reported and counted, in both streams") {
  for (const auto& c : {stream(16), stream(24, 32)}) {
    ear_fixture f;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    i2s::completion a, b, r;
    done_hook ha, hb, hr;
    start_detached(write_into(*p, samples(f, c, 200), a), &ha);
    start_detached(write_into(*p, samples(f, c, 100, 401), b), &hb);
    start_detached(read_into(*p, f.buffer(), 200, r), &hr);
    REQUIRE(f.run_until([&] { return f.far.frames >= 40; }));
    f.pass(80);
    REQUIRE(f.run_until([&] { return ha.done && hb.done && hr.done; }));
    CHECK(a.discontinuity);
    CHECK(!b.discontinuity);
    CHECK(r.discontinuity);
    CHECK_EQ(f.pcm.stats().underruns, 1u);
    CHECK_EQ(f.pcm.stats().overruns, 1u);
    CHECK_EQ(a.transferred, 200 * i2s::frame_bytes(c));
    CHECK_EQ(r.transferred, 200 * i2s::frame_bytes(c));
    CHECK(in_pairs(f.far.played));
    CHECK_EQ(f.far.played.back(), 600);
    CHECK_EQ(f.regs.violations, 0u);
    // The read's frames are whole, in order, with one gap.
    unsigned jumps = 0;
    std::int32_t last = 0;
    for (std::uint32_t i = 0; i < 200; ++i) {
      const auto left = i2s::load_sample(r.buffer.bytes(), 2 * i, c.sample_bits);
      CHECK_EQ(left % 2, 1);
      CHECK_EQ(i2s::load_sample(r.buffer.bytes(), 2 * i + 1, c.sample_bits), left + 1);
      jumps += left != last + 1 ? 1 : 0;
      last = left + 1;
    }
    CHECK_EQ(jumps, 1u);
  }
}

TEST_CASE("bcm2835 pcm: after a gap at any phase of a frame the channels keep their places") {
  // 64 bit clocks a frame at 48 kHz: 326 ns each.
  const auto c = stream(24, 32);
  for (std::int64_t phase = 0; phase < 64; ++phase) {
    ear_fixture f;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    i2s::completion a, b, r1, r2;
    REQUIRE(f.run(write_into(*p, samples(f, c, 3), a)));
    REQUIRE(f.run(read_into(*p, f.buffer(), 3, r1)));
    f.pass(40); // the receive FIFO fills and drops what comes
    f.regs.advance_to(f.now() + time::nanoseconds(326 * phase));
    REQUIRE(f.run(when_all_done(write_into(*p, samples(f, c, 40, 101), b),
                                read_into(*p, f.buffer(), 20, r2))));
    CHECK(b.discontinuity && r2.discontinuity);
    CHECK(in_pairs(f.far.played));
    CHECK_EQ(f.far.played.back(), 180);
    const auto first = i2s::load_sample(r2.buffer.bytes(), 0, 24);
    CHECK_EQ(first % 2, 1);
    CHECK_EQ(i2s::load_sample(r2.buffer.bytes(), 39, 24), first + 39);
    CHECK_EQ(f.regs.violations, 0u);
  }
}

TEST_CASE("bcm2835 pcm: a FIFO that runs dry while it is filled does not swap the channels") {
  // A stream resumed with register accesses of up to 16 bit clocks (5 us; two an access pair
  // are a word's 32), and with one access that takes a frame or more longer, at every place.
  const auto c = stream(24, 32);
  for (std::uint32_t n = 1; n <= 16 + 90; ++n) {
    ear_fixture f;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    i2s::completion a, b;
    REQUIRE(f.run(write_into(*p, samples(f, c, 2), a)));
    f.pass(5);
    f.regs.access_clocks = n <= 16 ? n : 4;
    f.regs.pause_in = n <= 16 ? 0 : n - 16;
    f.regs.pause_clocks = 64 + 7 * n;
    done_hook hook;
    start_detached(write_into(*p, samples(f, c, 60, 101), b), &hook);
    REQUIRE(f.run_until([&] { return hook.done; }));
    CHECK_EQ(err(b), no_error);
    CHECK(b.discontinuity);
    // Only the frames around the gap are not whole.
    const auto& played = f.far.played;
    int broken = 0;
    for (std::size_t i = 0; i + 1 < played.size(); i += 2)
      broken += in_pairs({played[i], played[i + 1]}) ? 0 : 1;
    CHECK(broken <= 3);
    CHECK_EQ(played.back(), 220);
    CHECK_EQ(f.regs.violations, 0u);
  }
}

TEST_CASE("bcm2835 pcm: a gap before a write's last words is reported by that write") {
  // The second write joins a stream with little left in the FIFO, and one access is slow.
  const auto c = stream(24, 32);
  int split = 0;
  for (std::uint32_t slow = 1; slow <= 24; ++slow) {
    ear_fixture f;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    i2s::completion a, b, last;
    done_hook ha, hb;
    start_detached(write_into(*p, samples(f, c, 10), a), &ha);
    REQUIRE(f.run_until([&] { return f.far.frames >= 8; }));
    f.regs.pause_in = (slow + 1) / 2;
    f.regs.pause_clocks = slow % 2 == 0 ? 200 : 400;
    start_detached(write_into(*p, samples(f, c, 2, 101), b), &hb);
    REQUIRE(f.run_until([&] { return ha.done && hb.done; }));
    const auto& played = f.far.played;
    const auto first = std::find(played.begin(), played.end(), 101);
    REQUIRE(first != played.end());
    // Split: a sample is missing (its channel's time went by), or silence is among them.
    if (played.end() - first != 4 || !counts_up({first, played.end()}, 101)) {
      ++split;
      CHECK(b.discontinuity);
    }
    f.regs.pause_in = 0;
    REQUIRE(f.run(write_into(*p, samples(f, c, 4, 201), last)));
    CHECK(in_pairs({played.end() - 8, played.end()})); // and the next is in its place
    CHECK_EQ(f.regs.violations, 0u);
  }
  CHECK(split >= 2);
}

TEST_CASE("bcm2835 pcm: a receive FIFO that overflows while it is emptied stays aligned") {
  const auto c = stream(24, 32);
  for (std::uint32_t n = 1; n <= 80; ++n) {
    ear_fixture f;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    i2s::completion a, b;
    REQUIRE(f.run(read_into(*p, f.buffer(), 2, a)));
    f.pass(50);
    f.regs.access_clocks = 2;
    f.regs.pause_in = n;
    f.regs.pause_clocks = 64 + 7 * n;
    done_hook hook;
    start_detached(read_into(*p, f.buffer(), 60, b), &hook);
    REQUIRE(f.run_until([&] { return hook.done; }));
    CHECK(b.discontinuity);
    bool aligned = true;
    for (std::uint32_t i = 0; i < 60; ++i) {
      const auto left = i2s::load_sample(b.buffer.bytes(), 2 * i, 24);
      aligned =
          aligned && left % 2 == 1 && i2s::load_sample(b.buffer.bytes(), 2 * i + 1, 24) == left + 1;
    }
    CHECK(aligned);
    CHECK_EQ(f.regs.violations, 0u);
  }
}

TEST_CASE("bcm2835 pcm: an overflow at any phase of a frame leaves only whole frames in a read") {
  const auto c = stream(24, 32);
  for (std::int64_t phase = 0; phase < 64; phase += 5) {
    ear_fixture f;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    i2s::completion r;
    done_hook hook;
    start_detached(read_into(*p, f.buffer(), 100, r), &hook);
    REQUIRE(f.run_until([&] { return f.far.sent >= 20; }));
    f.regs.advance_to(f.now() + time::nanoseconds(326 * phase));
    (void)f.pcm.poll();
    f.pass(50);
    REQUIRE(f.run_until([&] { return hook.done; }));
    CHECK(r.discontinuity);
    bool whole = true;
    for (std::uint32_t i = 0; i < 100; ++i) {
      const auto left = i2s::load_sample(r.buffer.bytes(), 2 * i, 24);
      whole =
          whole && left % 2 == 1 && i2s::load_sample(r.buffer.bytes(), 2 * i + 1, 24) == left + 1;
    }
    CHECK(whole);
  }
}

TEST_CASE("bcm2835 pcm: a cancel stops a playing write after a whole frame") {
  struct cell {
    i2s::stream_config config;
    std::size_t depth; // an odd one is full within a frame of two words
  };
  for (const auto& [c, depth] :
       {cell{stream(16), 64}, cell{stream(24, 32), 64}, cell{stream(24, 32), 63}}) {
    ear_fixture f;
    f.regs.depth = depth;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    io::cancel_source src;
    i2s::completion a, b;
    done_hook ha, hb;
    start_detached(write_into(*p, samples(f, c, 300), a, src.token()), &ha);
    start_detached(write_into(*p, samples(f, c, 4, 1001), b), &hb);
    REQUIRE(f.run_until([&] { return f.far.frames >= 70; }));
    src.request_cancel();
    REQUIRE(f.run_until([&] { return ha.done && hb.done; }));
    CHECK_EQ(err(a), error::canceled);
    CHECK(a.transferred > 0 && a.transferred < 300 * i2s::frame_bytes(c));
    CHECK_EQ(a.transferred % i2s::frame_bytes(c), 0u);
    CHECK_EQ(err(b), no_error);
    CHECK(!b.discontinuity);
    const std::size_t cut = a.transferred / i2s::sample_bytes(c.sample_bits);
    REQUIRE(f.far.played.size() == cut + 8);
    CHECK_EQ(f.far.played[cut - 1], static_cast<std::int32_t>(cut));
    CHECK_EQ(f.far.played[cut], 1001);
    CHECK_EQ(f.regs.violations, 0u);
  }
}

TEST_CASE("bcm2835 pcm: a cancel within a frame of a read leaves the next read aligned") {
  const auto c = stream(24, 32);
  for (std::int64_t phase = 0; phase < 64; phase += 5) {
    ear_fixture f;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    io::cancel_source src;
    i2s::completion a, b;
    done_hook ha, hb;
    start_detached(read_into(*p, f.buffer(), 60, a, src.token()), &ha);
    start_detached(read_into(*p, f.buffer(), 2, b), &hb);
    REQUIRE(f.run_until([&] { return f.far.sent >= 20; }));
    f.regs.advance_to(f.now() + time::nanoseconds(326 * phase));
    src.request_cancel();
    REQUIRE(f.run_until([&] { return ha.done && hb.done; }));
    CHECK_EQ(err(a), error::canceled);
    CHECK(a.transferred > 0 && a.transferred % 8 == 0);
    CHECK_EQ(a.buffer.size(), a.transferred);
    CHECK_EQ(err(b), no_error);
    CHECK(!b.discontinuity);
    const auto first = i2s::load_sample(b.buffer.bytes(), 0, 24);
    CHECK_EQ(first % 2, 1);
    CHECK_EQ(i2s::load_sample(b.buffer.bytes(), 3, 24), first + 3);
  }
}

TEST_CASE("bcm2835 pcm: stop ends both streams at once with what moved") {
  ear_fixture f;
  const auto c = stream(16);
  auto p = f.pcm.open(c);
  REQUIRE(p.has_value());
  i2s::completion a, r, b;
  done_hook ha, hr;
  start_detached(write_into(*p, samples(f, c, 300), a), &ha);
  start_detached(read_into(*p, f.buffer(), 300, r), &hr);
  REQUIRE(f.run_until([&] { return f.far.frames >= 150; }));
  p->stop();
  CHECK_EQ(f.regs.cs, 0u);
  CHECK(!f.clk.state(bcm2835::clocks::pcm).enabled);
  const std::uint64_t heard = f.far.frames;
  REQUIRE(f.run_until([&] { return ha.done && hr.done; }));
  CHECK_EQ(err(a), error::stopped);
  CHECK(a.transferred > 0 && a.transferred <= 4 * heard);
  CHECK_EQ(err(r), error::stopped);
  CHECK(r.transferred > 0 && r.transferred == r.buffer.size());
  f.far.played.clear();
  REQUIRE(f.run(write_into(*p, samples(f, c, 2, 7), b)));
  CHECK_EQ(err(b), no_error);
  CHECK(!b.discontinuity);
  CHECK(f.far.played == std::vector<std::int32_t>({7, 8, 9, 10})); // none of the old stream's
  CHECK_EQ(f.regs.violations, 0u);
}

namespace {
// Closes a port three quarters through a read of `frames` frames of two bytes, and opens
// another format before poll() completes the read. Whether it then holds what arrived.
bool closed_read_holds(std::uint32_t frames) {
  ear_fixture f;
  i2s::completion r;
  done_hook hr;
  {
    auto p = f.pcm.open(stream(8, 0, 1, i2s::format::dsp_a));
    if (!p || i2s::frame_bytes(stream(8, 0, 1)) != 2)
      return false;
    start_detached(read_into(*p, f.buffer(), frames, r), &hr);
    if (!f.run_until([&] { return f.far.sent >= frames * 3 / 4; }) || hr.done)
      return false;
  }
  auto next = f.pcm.open(stream(32));
  if (!next || !f.run_until([&] { return hr.done; }))
    return false;
  // Of the frames sent, a FIFO's at most were not read yet.
  const std::uint32_t got = r.transferred / 2;
  return err(r) == error::stopped && got <= f.far.sent &&
         got + bcm2835::pcm_fifo_words >= f.far.sent && r.buffer.size() == r.transferred;
}
} // namespace

TEST_CASE("bcm2835 pcm: a read a closed port ended counts its bytes in its own format") {
  CHECK(closed_read_holds(400));
  CHECK(testing::holds_in_child([] { return closed_read_holds(2000); })); // of 4096 bytes
}

TEST_CASE("bcm2835 pcm: the cancel of a queued operation, and stop, are due at once") {
  for (const bool reads : {false, true}) {
    ear_fixture ear;
    const auto c = stream(16);
    auto port = ear.pcm.open(c);
    REQUIRE(port.has_value());
    i2s::completion a, b;
    done_hook ha, hb;
    io::cancel_source cancel;
    const auto start = [&](i2s::completion& out, done_hook& hook, io::cancel_token t) {
      if (reads)
        start_detached(read_into(*port, ear.buffer(), 300, out, t), &hook);
      else
        start_detached(write_into(*port, samples(ear, c, 300), out, t), &hook);
    };
    start(a, ha, {});
    start(b, hb, cancel.token()); // waits behind the first
    REQUIRE(ear.run_until([&] { return (reads ? ear.far.sent : ear.far.frames) >= 100; }));
    while (ear.pcm.poll()) {
    }
    CHECK(ear.pcm.next_due() > ear.now());
    cancel.request_cancel();
    CHECK(ear.pcm.next_due() <= ear.now());
    while (ear.pcm.poll()) {
    }
    CHECK(hb.done && !ha.done);
    CHECK_EQ(err(b), error::canceled);
    CHECK(ear.pcm.next_due() > ear.now());
    port->stop();
    CHECK(ear.pcm.next_due() <= ear.now());
    while (ear.pcm.poll()) {
    }
    CHECK(ha.done);
    CHECK_EQ(err(a), error::stopped);
    CHECK(ear.pcm.next_due() == time::instant::max());
  }
}

TEST_CASE("bcm2835 pcm: with no bit clock both directions time out, then start afresh") {
  ear_fixture f;
  auto c = stream(16);
  c.role = i2s::role::target;
  auto p = f.pcm.open(c);
  REQUIRE(p.has_value());
  i2s::completion a, r, b, q;
  const time::instant asked = f.now();
  REQUIRE(
      f.run(when_all_done(write_into(*p, samples(f, c, 2), a), read_into(*p, f.buffer(), 2, r))));
  CHECK_EQ(err(a), error::timeout);
  CHECK_EQ(err(r), error::timeout);
  CHECK_EQ(a.transferred + r.transferred, 0u);
  const auto waited = f.now() - asked;
  CHECK(waited >= time::milliseconds(10) && waited < time::milliseconds(11));
  CHECK_EQ(f.regs.cs, 0u);
  f.regs.far_hz = 1'536'000;
  REQUIRE(f.run(
      when_all_done(write_into(*p, samples(f, c, 2, 3), b), read_into(*p, f.buffer(), 2, q))));
  CHECK_EQ(err(b), no_error);
  CHECK_EQ(err(q), no_error);
  CHECK(b.discontinuity && q.discontinuity);
  CHECK(counts_up(f.far.played, 3));
  CHECK_EQ(f.pcm.stats().timeouts, 1u);
}

TEST_CASE("bcm2835 pcm: a bit clock that goes away in a stream is a timeout with what moved") {
  auto c = stream(16);
  c.role = i2s::role::target;
  for (const bool reads : {false, true}) { // each direction has a bound of its own
    ear_fixture f;
    f.regs.far_hz = 1'536'000;
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    i2s::completion done;
    done_hook hook;
    start_detached(reads ? read_into(*p, f.buffer(), 300, done)
                         : write_into(*p, samples(f, c, 300), done),
                   &hook);
    REQUIRE(f.run_until([&] { return (reads ? f.far.sent : f.far.frames) >= 150; }));
    f.regs.stalled = true;
    const time::instant gone = f.now();
    REQUIRE(f.run_until([&] { return hook.done; }));
    CHECK(f.now() - gone < time::milliseconds(12)); // the FIFO's 1.4 ms and the slack
    CHECK_EQ(err(done), error::timeout);
    CHECK(done.transferred > 0);
    CHECK_EQ(f.pcm.stats().timeouts, 1u);
  }
}

TEST_CASE("bcm2835 pcm: a generator that does not stop is fault until it does") {
  ear_fixture f;
  const auto c = stream(16);
  auto p = f.pcm.open(c);
  REQUIRE(p.has_value());
  i2s::completion a, b;
  REQUIRE(f.run(write_into(*p, samples(f, c, 2), a)));
  f.clock_regs.stuck_busy = true;
  p->stop();
  REQUIRE(f.run(write_into(*p, samples(f, c, 2), a)));
  CHECK_EQ(err(a), error::fault);
  CHECK_EQ(a.buffer.size(), 8u);
  CHECK_EQ(f.pcm.stats().faults, 1u);
  f.clock_regs.stuck_busy = false;
  REQUIRE(f.run(write_into(*p, samples(f, c, 2), b)));
  CHECK_EQ(err(b), no_error);
  CHECK(b.discontinuity);
  CHECK_EQ(f.clock_regs.violations, 0u);
}

TEST_CASE("bcm2835 pcm: a preload that fills the FIFO measures its depth") {
  for (const std::size_t depth : {std::size_t{32}, std::size_t{128}}) {
    ear_fixture f;
    f.regs.depth = depth;
    const auto c = stream(16);
    auto p = f.pcm.open(c);
    REQUIRE(p.has_value());
    CHECK_EQ(f.pcm.fifo_words(), 64u);
    i2s::completion a, b;
    done_hook ha, hb;
    start_detached(write_into(*p, samples(f, c, 200), a), &ha);
    start_detached(write_into(*p, samples(f, c, 200, 401), b), &hb);
    bool early = false;
    REQUIRE(f.run_until([&] {
      early = early || (ha.done && f.far.frames < 200);
      return ha.done && hb.done;
    }));
    CHECK_EQ(f.pcm.fifo_words(), depth);
    CHECK(!early);
    CHECK(!a.discontinuity && !b.discontinuity);
    CHECK(counts_up(f.far.played));
    CHECK_EQ(f.regs.violations, 0u);
  }
}

TEST_CASE("bcm2835 pcm: an open stream with nothing queued needs no poll and reads nothing") {
  ear_fixture f;
  const auto c = stream(16);
  auto p = f.pcm.open(c);
  REQUIRE(p.has_value());
  i2s::completion a, r;
  REQUIRE(
      f.run(when_all_done(write_into(*p, samples(f, c, 2), a), read_into(*p, f.buffer(), 2, r))));
  CHECK(f.pcm.next_due() == time::instant::max());
  const std::uint64_t reads = f.regs.cs_reads;
  for (int i = 0; i < 100; ++i)
    CHECK(!f.pcm.poll());
  CHECK_EQ(f.regs.cs_reads, reads);
}

TEST_CASE("bcm2835 pcm: a full queue is no_buffer_space at once") {
  ear_fixture f;
  const auto c = stream(16);
  auto p = f.pcm.open(c);
  REQUIRE(p.has_value());
  std::array<i2s::completion, 9> out{};
  std::array<done_hook, 9> hooks;
  for (std::size_t i = 0; i < 9; ++i)
    start_detached(write_into(*p, samples(f, c, 1), out[i]), &hooks[i]);
  CHECK(hooks[8].done);
  CHECK_EQ(err(out[8]), error::no_buffer_space);
  CHECK_EQ(out[8].buffer.size(), 4u);
  REQUIRE(f.run_until([&] { return hooks[7].done; }));
  CHECK_EQ(err(out[7]), no_error);
}
