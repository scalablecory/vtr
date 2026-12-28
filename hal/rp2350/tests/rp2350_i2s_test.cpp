// I2S over PIO and DMA, against models of both: what an ear on the three wires hears, bit by bit,
// is what the program wrote, whatever the program does meanwhile.
#include "i2s_bench.hpp"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace i2s_tests;
using i2s::error;

static_assert(i2s::controller<bench::controller_type>);
static_assert(i2s::output<bench::port_type>);

namespace {

constexpr auto no_error = static_cast<error>(0xff);
error why(const i2s::completion& of) { return of.status ? no_error : of.status.error(); }

// Frames whose samples count up, never 0, so that each frame says which one it is.
constexpr std::uint32_t most_frames = 16'000;
std::int32_t left_of(std::uint32_t frame) {
  return static_cast<std::int32_t>(2 * (frame % most_frames) + 1);
}
vtr::lease numbered(bench& on, std::uint32_t first, std::uint32_t frames) {
  vtr::lease out = on.pool.try_acquire();
  const auto bytes = out.append(4 * frames);
  for (std::uint32_t i = 0; i < frames; ++i) {
    i2s::store_sample(bytes, 2 * i, 16, left_of(first + i));
    i2s::store_sample(bytes, 2 * i + 1, 16, left_of(first + i) + 1);
  }
  return out;
}

// What was heard, as runs of numbered frames with the silence before each. Empty when a frame is
// neither silent nor a whole numbered one.
struct heard_run {
  std::uint32_t first = 0, frames = 0, silence = 0;
};
std::vector<heard_run> runs_of(const bench& on) {
  std::vector<heard_run> out;
  std::uint32_t silence = 0;
  for (const auto& each : on.chip.ear.frames) {
    if (each.silent()) {
      ++silence;
      continue;
    }
    const auto left = static_cast<std::uint32_t>(each.sample(each.left, 16));
    if (left % 2 != 1 || each.sample(each.right, 16) != static_cast<std::int32_t>(left) + 1)
      return {};
    const std::uint32_t number = left / 2;
    if (out.empty() || silence != 0 || number != out.back().first + out.back().frames)
      out.push_back({number, 0, silence});
    ++out.back().frames;
    silence = 0;
  }
  return out;
}

vtr::task<void> write_into(bench::port_type& port, vtr::lease data, i2s::completion& out,
                           vtr::io::cancel_token cancel = {}) {
  out = co_await port.write(std::move(data), cancel);
}

// A program with two buffers, as i2s::play is one: while one plays the other is filled.
struct told_write {
  std::uint32_t first = 0, frames = 0;
  bool gap = false;
};
struct player {
  bench& on;
  bench::port_type& port;
  std::uint32_t writes = 0; // still to make
  std::uint32_t next = 0;
  std::vector<told_write> told{};
  bool good = true;

  vtr::task<void> half() {
    while (writes != 0) {
      --writes;
      const std::uint32_t frames = 1 + on.any(40), first = next;
      next += frames;
      const std::size_t place = told.size();
      told.push_back({first, frames, false});
      const auto done = co_await port.write(numbered(on, first, frames));
      good = good && done.status.has_value() && done.transferred == 4 * frames;
      told[place].gap = done.discontinuity;
    }
  }
  vtr::task<void> both() { co_await vtr::when_all(half(), half()); }
};

// Whether the ear heard just what was told: every frame once and in order, and silence before a
// write only when it said so.
std::string_view fault_of(const bench& on, const player& by) {
  std::vector<heard_run> heard = runs_of(on);
  if (heard.empty())
    return "a frame is not one of the program's";
  std::uint32_t at = 0;
  std::size_t run = 0;
  for (const told_write& each : by.told) {
    const bool begins = run < heard.size() && heard[run].first == each.first && at == each.first;
    if (at != 0 && begins != each.gap)
      return begins ? "a gap was not told" : "a gap was told and not heard";
    if (begins && at != 0 && heard[run].silence == 0)
      return "frames are missing";
    if (begins)
      ++run;
    at += each.frames;
  }
  if (run != heard.size())
    return "a gap in the middle of a write";
  std::uint32_t frames = 0;
  for (const heard_run& each : heard)
    frames += each.frames;
  return frames == at ? "" : "not every frame was heard";
}

} // namespace

TEST_CASE("rp2350 i2s: it passes the I2S contract as a controller that plays") {
  for (const std::string_view name : i2s::testing::case_names) {
    const auto on = std::make_unique<contract_bench>(name == "wide_samples" ? 32 : 16);
    const auto said = i2s::testing::run_case(*on, name);
    if (!said.ok())
      std::fprintf(stderr, "  i2s contract case %s failed at line %d: %s\n", said.suite_case,
                   said.line, said.expr);
    CHECK(said.ok());
    CHECK_EQ(on->chip.faults(), 0u);
  }
}

TEST_CASE("rp2350 i2s: over random lateness each frame is heard once, and each gap is told") {
  unsigned gaps = 0, joined = 0;
  for (std::uint64_t seed = 1; seed <= 40; ++seed) { // 600 passed too, once
    const auto on = std::make_unique<bench>();
    on->dice = vtr::random::seeded_source(seed);
    on->chip.access_cycles = 1 + on->any(60);
    on->lateness = [](bench& self) -> std::uint64_t {
      switch (self.any(4)) {
      case 0:
        return 0;
      case 1: // about as long as the FIFO holds
        return self.any(6 * frame_cycles);
      case 2: // about as long as two writes
        return self.any(90 * frame_cycles);
      default:
        return self.any(400);
      }
    };
    auto port = on->sound.open({});
    REQUIRE(port.has_value());
    player by{*on, *port, 20};
    REQUIRE(on->run(by.both()));
    CHECK(by.good);
    CHECK_EQ(fault_of(*on, by), "");
    CHECK_EQ(on->chip.faults(), 0u);
    unsigned told = 0;
    for (const told_write& each : by.told)
      told += each.gap ? 1 : 0;
    CHECK_EQ(on->sound.gaps(), told);
    gaps += told;
    joined += static_cast<unsigned>(by.told.size()) - told;
  }
  CHECK(gaps > 100); // both kinds are there
  CHECK(joined > 300);
}

TEST_CASE("rp2350 i2s: a write that comes at any moment around the end of the one before") {
  unsigned gaps = 0, joined = 0;
  for (std::uint64_t late = 0; late < 7 * frame_cycles; late += 61) {
    const auto on = std::make_unique<bench>();
    auto port = on->sound.open({});
    REQUIRE(port.has_value());
    i2s::completion first, second;
    done_hook ended_first, ended_second;
    vtr::start_detached(write_into(*port, numbered(*on, 0, 9), first), &ended_first);
    (void)on->sound.poll();
    // The player is through before the FIFO is empty: four frames before the end.
    while (on->chip.dma.busy(0))
      on->chip.pass(1);
    on->chip.pass(late);
    vtr::start_detached(write_into(*port, numbered(*on, 9, 5), second), &ended_second);
    while (!ended_second.done)
      REQUIRE(on->step());
    CHECK(ended_first.done);
    const std::vector<heard_run> heard = runs_of(*on);
    REQUIRE(!heard.empty());
    CHECK_EQ(heard.size(), second.discontinuity ? 2u : 1u);
    CHECK_EQ(heard.back().first + heard.back().frames, 14u);
    CHECK_EQ(heard.front().first, 0u);
    CHECK_EQ(on->chip.faults(), 0u);
    ++(second.discontinuity ? gaps : joined);
  }
  CHECK(gaps > 50);
  CHECK(joined > 100);
}

TEST_CASE("rp2350 i2s: a write just after the last one was told says that there was silence") {
  for (std::uint64_t late = 0; late < 2 * frame_cycles; late += 61) {
    bench on;
    auto port = on.sound.open({});
    REQUIRE(port.has_value());
    i2s::completion first, second;
    REQUIRE(on.run(write_into(*port, numbered(on, 0, 9), first)));
    CHECK(!first.discontinuity);
    on.chip.pass(late);
    REQUIRE(on.run(write_into(*port, numbered(on, 9, 5), second)));
    CHECK(second.discontinuity);
    CHECK_EQ(on.sound.gaps(), 1u);
    const std::vector<heard_run> heard = runs_of(on);
    REQUIRE(heard.size() == 2);
    CHECK_EQ(heard[1].first, 9u);
    CHECK_EQ(heard[1].frames, 5u);
  }
}

TEST_CASE("rp2350 i2s: after a late write's place there is silence, not what lies behind it") {
  bench on;
  auto port = on.sound.open({});
  REQUIRE(port.has_value());
  // The lease ends in the middle of its buffer, and more numbered frames stand behind it.
  vtr::lease data = numbered(on, 0, 200);
  data.set_region(0, 4 * 100);
  i2s::completion done;
  REQUIRE(on.run(write_into(*port, std::move(data), done)));
  CHECK(done.status.has_value());
  on.pass(500); // and nobody looks
  const std::vector<heard_run> heard = runs_of(on);
  REQUIRE(heard.size() == 1);
  CHECK_EQ(heard[0].frames, 100u);
  CHECK(on.chip.ear.frames.size() >= 599); // the clocks run on, with silence
  CHECK_EQ(on.chip.ear.stops, 0u);
  CHECK_EQ(on.sound.gaps(), 0u); // the end of a sound is none
  CHECK_EQ(on.chip.faults(), 0u);
}

TEST_CASE("rp2350 i2s: every width of a sample in every slot is heard as it was written") {
  for (const unsigned slot : {8u, 9u, 16u, 17u, 24u, 31u, 32u})
    for (unsigned bits = 8; bits <= slot; ++bits) {
      const auto on = std::make_unique<bench>(slot);
      i2s::stream_config config;
      config.sample_bits = static_cast<std::uint8_t>(bits);
      config.slot_bits = static_cast<std::uint8_t>(slot);
      auto port = on->sound.open(config);
      REQUIRE(port.has_value());
      const auto top = static_cast<std::int32_t>((std::uint32_t{1} << (bits - 1)) - 1);
      const std::int32_t said[8] = {top, -top - 1, 1, -1, -top, 0x55, top / 3, 2};
      vtr::lease data = on->pool.try_acquire();
      const auto bytes = data.append(8 * i2s::sample_bytes(config.sample_bits));
      for (std::uint32_t i = 0; i < 8; ++i)
        i2s::store_sample(bytes, i, config.sample_bits, said[i]);
      i2s::completion done;
      REQUIRE(on->run(write_into(*port, std::move(data), done)));
      CHECK(done.status.has_value());
      const auto& frames = on->chip.ear.frames;
      REQUIRE(frames.size() >= 4);
      for (std::size_t i = 0; i < 4; ++i) {
        CHECK_EQ(frames[i].sample(frames[i].left, bits), said[2 * i]);
        CHECK_EQ(frames[i].sample(frames[i].right, bits), said[2 * i + 1]);
      }
      if (slot > bits) { // zeros behind the sample
        CHECK_EQ(frames[1].right << bits, 0u);
      }
      CHECK_EQ(on->chip.faults(), 0u);
    }
}

TEST_CASE("rp2350 i2s: 48 kHz is exact, 44.1 kHz off by 41 millionths, no edge by over a cycle") {
  struct row {
    std::uint32_t rate, really;
    std::uint64_t cycles; // for 1000 frames, from the divider
  };
  for (const row each : {row{48'000, 48'000, 3'125'000}, row{44'100, 44'098, 3'401'500}}) {
    bench on;
    i2s::stream_config config;
    config.frame_rate = each.rate;
    auto port = on.sound.open(config);
    REQUIRE(port.has_value());
    CHECK_EQ(port->frame_rate(), each.really);
    i2s::completion done;
    REQUIRE(on.run(write_into(*port, numbered(on, 0, 10), done)));
    on.pass(1200);
    const auto& frames = on.chip.ear.frames;
    REQUIRE(frames.size() > 1001);
    const std::uint64_t took = frames[1001].at - frames[1].at;
    CHECK(took >= each.cycles - 1);
    CHECK(took <= each.cycles + 1);
    CHECK(on.chip.ear.longest - on.chip.ear.shortest <= 1);
  }
  using rp::pio::i2s_clock_for;
  i2s::stream_config config;
  for (const std::uint32_t rate :
       {8'000u, 11'025u, 16'000u, 22'050u, 32'000u, 88'200u, 96'000u, 176'400u, 192'000u})
    for (const std::uint8_t slot : {std::uint8_t{16}, std::uint8_t{24}, std::uint8_t{32}}) {
      config.frame_rate = rate;
      config.slot_bits = slot;
      CHECK(i2s_clock_for(sys_hz, config).has_value());
    }
  config.frame_rate = 768'000; // 3.05 cycles a bit clock's quarter are too few to be right
  config.slot_bits = 32;
  CHECK(!i2s_clock_for(sys_hz, config).has_value());
  config.frame_rate = 499'168; // the best divider is 0.17 % off
  CHECK(!i2s_clock_for(sys_hz, config).has_value());
  config.frame_rate = 4; // and this divider is too large
  CHECK(!i2s_clock_for(sys_hz, config).has_value());
}

TEST_CASE("rp2350 i2s: a cancel ends the playing write with a whole frame, and the next follows") {
  unsigned in_the_middle = 0;
  for (std::uint64_t when = 0; when < 14 * frame_cycles; when += 397) {
    const auto on = std::make_unique<bench>();
    on->chip.access_cycles = 1 + when % 41;
    if (when % 3 == 0) // a DMA that others keep busy: its last sample comes later
      on->chip.dma.start_steps = 200;
    auto port = on->sound.open({});
    REQUIRE(port.has_value());
    vtr::io::cancel_source source;
    i2s::completion first, second, third;
    done_hook ended[3];
    vtr::start_detached(write_into(*port, numbered(*on, 0, 12), first, source.token()), &ended[0]);
    vtr::start_detached(write_into(*port, numbered(*on, 100, 5), second), &ended[1]);
    vtr::start_detached(write_into(*port, numbered(*on, 105, 5), third), &ended[2]);
    (void)on->sound.poll();
    on->chip.pass(when);
    source.request_cancel();
    while (!ended[2].done)
      REQUIRE(on->step());
    CHECK(ended[0].done);
    CHECK(second.status.has_value());
    CHECK(third.status.has_value());
    CHECK(!second.discontinuity);
    CHECK(!third.discontinuity);
    const std::vector<heard_run> heard = runs_of(*on);
    REQUIRE(!heard.empty());
    CHECK_EQ(heard.back().first, 100u);
    CHECK_EQ(heard.back().frames, 10u);
    CHECK_EQ(heard.back().silence, 0u);
    const std::uint32_t went = heard.size() == 1 ? 0 : heard.front().frames;
    CHECK_EQ(first.transferred, 4 * went);
    if (went == 12) {
      CHECK(first.status.has_value());
    } else {
      CHECK(why(first) == error::canceled);
      ++in_the_middle;
    }
    CHECK_EQ(on->chip.faults(), 0u);
  }
  CHECK(in_the_middle > 20);
}

TEST_CASE("rp2350 i2s: a cancel of the write that the chip already knows takes it out") {
  bench on;
  auto port = on.sound.open({});
  REQUIRE(port.has_value());
  vtr::io::cancel_source source;
  i2s::completion done[3];
  done_hook ended[3];
  vtr::start_detached(write_into(*port, numbered(on, 0, 50), done[0]), &ended[0]);
  vtr::start_detached(write_into(*port, numbered(on, 200, 50), done[1], source.token()), &ended[1]);
  vtr::start_detached(write_into(*port, numbered(on, 50, 50), done[2]), &ended[2]);
  (void)on.sound.poll();
  on.pass(10);
  source.request_cancel();
  (void)on.sound.poll();
  CHECK(ended[1].done);
  CHECK(why(done[1]) == error::canceled);
  CHECK_EQ(done[1].transferred, 0u);
  while (!ended[2].done)
    REQUIRE(on.step());
  const std::vector<heard_run> heard = runs_of(on);
  REQUIRE(heard.size() == 1);
  CHECK_EQ(heard[0].frames, 100u);
  CHECK_EQ(on.sound.gaps(), 0u);
  CHECK_EQ(on.chip.faults(), 0u);
}

TEST_CASE("rp2350 i2s: stop() ends the clocks and the DMA at once, with the wires low") {
  for (std::uint64_t when = 0; when < 15 * frame_cycles; when += 211) {
    const auto on = std::make_unique<bench>();
    auto port = on->sound.open({});
    REQUIRE(port.has_value());
    i2s::completion done[3];
    done_hook ended[3];
    for (std::uint32_t i = 0; i < 3; ++i)
      vtr::start_detached(write_into(*port, numbered(*on, 6 * i, 6), done[i]), &ended[i]);
    (void)on->sound.poll();
    on->chip.pass(when);
    port->stop();
    CHECK(!on->chip.pio.level(data_pin));
    CHECK(!on->chip.pio.level(clock_pin));
    CHECK(!on->chip.pio.level(clock_pin + 1));
    CHECK(!on->chip.dma.active());
    const std::uint64_t edges = on->chip.ear.word_edges;
    on->pass(20);
    CHECK_EQ(on->chip.ear.word_edges, edges);
    CHECK(on->chip.ear.stops <= 1); // none when it had not begun
    while (on->sound.poll()) {
    }
    std::uint32_t told = 0;
    for (std::uint32_t i = 0; i < 3; ++i) {
      REQUIRE(ended[i].done);
      CHECK(why(done[i]) == error::stopped);
      told += done[i].transferred / 4;
    }
    // The frame that was on the wires counts as played; the ear drops it.
    std::uint32_t heard = 0;
    for (const auto& each : on->chip.ear.frames)
      heard += each.silent() ? 0 : 1;
    CHECK(told >= heard);
    CHECK(told <= heard + 1);
    // It can be started again, and begins as at first.
    i2s::completion again;
    on->chip.ear.frames.clear();
    REQUIRE(on->run(write_into(*port, numbered(*on, 1000, 6), again)));
    CHECK(again.status.has_value());
    CHECK(!again.discontinuity);
    const std::vector<heard_run> after = runs_of(*on);
    REQUIRE(after.size() == 1);
    CHECK_EQ(after[0].first, 1000u);
    CHECK_EQ(after[0].frames, 6u);
    CHECK_EQ(after[0].silence, 0u);
    CHECK_EQ(on->chip.faults(), 0u);
  }
}

TEST_CASE("rp2350 i2s: a port that goes in the middle ends the sound, and can be opened again") {
  bench on;
  i2s::completion done;
  done_hook ended;
  {
    auto port = on.sound.open({});
    REQUIRE(port.has_value());
    vtr::start_detached(write_into(*port, numbered(on, 0, 100), done), &ended);
    (void)on.sound.poll();
    on.pass(20);
    CHECK(on.chip.dma.active());
  }
  CHECK(!on.chip.dma.active());
  CHECK(!on.chip.pio.active());
  (void)on.sound.poll();
  CHECK(ended.done);
  CHECK(why(done) == error::stopped);
  CHECK(!on.chip.line());
  i2s::stream_config other;
  other.frame_rate = 44'100;
  CHECK(on.sound.open(other).has_value());
}

TEST_CASE("rp2350 i2s: a bus error is told, and the writes behind it are played") {
  for (const unsigned channel : {0u, 1u}) {
    bench on;
    on.chip.access_cycles = 60; // so that the ear hears the clock stop, and begins anew
    auto port = on.sound.open({});
    REQUIRE(port.has_value());
    i2s::completion done[3];
    done_hook ended[3];
    for (std::uint32_t i = 0; i < 3; ++i)
      vtr::start_detached(write_into(*port, numbered(on, 50 * i, 50), done[i]), &ended[i]);
    (void)on.sound.poll();
    on.pass(10);
    on.chip.dma.fail_next(channel, true);
    while (!ended[2].done)
      REQUIRE(on.step());
    CHECK(why(done[0]) == error::fault);
    CHECK_EQ(done[0].transferred, channel == 0 ? 4u * 14 : 4u * 50); // four in the FIFO
    CHECK(done[1].status.has_value());
    CHECK(done[1].discontinuity);
    CHECK(done[2].status.has_value());
    CHECK(!done[2].discontinuity);
    CHECK_EQ(on.sound.faults(), 1u);
    CHECK_EQ(on.sound.gaps(), 1u);
    const std::vector<heard_run> heard = runs_of(on);
    REQUIRE(heard.size() == 2);
    CHECK_EQ(heard[1].first, 50u);
    CHECK_EQ(heard[1].frames, 100u);
    CHECK_EQ(on.chip.dma.refused + on.chip.dma.live, 0u);
  }
}

namespace {
// Three writes in a row, of `frames` frames each; the first is armed or plays after one poll.
struct three_writes {
  bench on;
  i2s::result<bench::port_type> port = on.sound.open({});
  i2s::completion done[3];
  done_hook ended[3];
  explicit three_writes(std::uint32_t frames, vtr::io::cancel_token cancel = {},
                        std::uint32_t of = 0) {
    for (std::uint32_t i = 0; i < 3; ++i)
      vtr::start_detached(write_into(*port, numbered(on, frames * i, frames), done[i],
                                     i == of ? cancel : vtr::io::cancel_token{}),
                          &ended[i]);
    (void)on.sound.poll();
  }
  bool to_the_end() {
    while (!ended[2].done)
      if (!on.step())
        return false;
    return true;
  }
};
} // namespace

TEST_CASE("rp2350 i2s: a look in any cycle around the end of a write sees whether the next plays") {
  std::uint64_t end = 0; // when the player is through with the first write
  {
    const auto by = std::make_unique<three_writes>(9);
    for (; by->on.chip.dma.completions[0] == 0; ++end)
      by->on.chip.pass(1);
  }
  for (std::uint64_t look = end - 80; look < end + 30; ++look) {
    const auto by = std::make_unique<three_writes>(9);
    by->on.chip.pass(look);
    (void)by->on.sound.poll();
    REQUIRE(by->to_the_end());
    CHECK(!by->done[1].discontinuity);
    CHECK(!by->done[2].discontinuity);
    const std::vector<heard_run> heard = runs_of(by->on);
    REQUIRE(heard.size() == 1);
    CHECK_EQ(heard[0].frames, 27u);
    CHECK_EQ(by->on.chip.faults(), 0u);
  }
}

TEST_CASE("rp2350 i2s: a bus error at the first sample of a write is that write's, not the one's "
          "before") {
  // The chip went on to the second write by itself, and its first sample cannot be read.
  const auto up_to_the_error = [](three_writes& by, std::uint64_t cycles) {
    std::uint64_t at = 0;
    for (; at < cycles; ++at) {
      by.on.chip.pass(1);
      if (by.on.chip.dma.completions[1] == 0 && by.on.chip.dma.completions[0] == 1)
        by.on.chip.dma.fail_next(0, true);
      if (by.on.chip.dma.completions[1] == 1 && !by.on.chip.dma.active())
        break;
    }
    return at;
  };
  std::uint64_t error = 0;
  {
    const auto by = std::make_unique<three_writes>(9);
    error = up_to_the_error(*by, 100 * frame_cycles);
    REQUIRE(error < 100 * frame_cycles);
  }
  for (std::uint64_t look = error - 40; look < error + 5; ++look) {
    const auto by = std::make_unique<three_writes>(9);
    (void)up_to_the_error(*by, look);
    (void)by->on.sound.poll();
    REQUIRE(by->to_the_end());
    CHECK(by->done[0].status.has_value());
    CHECK(why(by->done[1]) == error::fault);
    CHECK_EQ(by->done[1].transferred, 0u);
    CHECK(by->done[2].status.has_value());
    CHECK(by->done[2].discontinuity);
    CHECK_EQ(by->on.sound.faults(), 1u);
  }
}

TEST_CASE(
    "rp2350 i2s: a cancel in any cycle in which the chip goes on to that write tells what was "
    "heard") {
  std::uint64_t end = 0;
  {
    const auto by = std::make_unique<three_writes>(9);
    for (; by->on.chip.dma.completions[0] == 0; ++end)
      by->on.chip.pass(1);
  }
  unsigned armed = 0, played = 0; // what the chip had made of it by then
  for (std::uint64_t when = end - 80; when < end + 30; ++when) {
    vtr::io::cancel_source stop;
    const auto by = std::make_unique<three_writes>(9, stop.token(), 1);
    by->on.chip.pass(when);
    ++(by->on.chip.dma.completions[1] == 0 ? armed : played);
    stop.request_cancel();
    REQUIRE(by->to_the_end());
    CHECK(by->done[0].status.has_value());
    CHECK(why(by->done[1]) == error::canceled);
    CHECK(by->done[2].status.has_value());
    std::uint32_t frames = 0;
    const std::vector<heard_run> heard = runs_of(by->on);
    REQUIRE(!heard.empty());
    for (const heard_run& each : heard)
      frames += each.frames;
    CHECK_EQ(frames, 18 + by->done[1].transferred / 4);
    CHECK_EQ(by->on.chip.faults(), 0u);
  }
  CHECK(armed > 60);
  CHECK(played > 10);
}

TEST_CASE("rp2350 i2s: a bus error just as the next write comes is the playing one's") {
  for (std::uint64_t early = 0; early < 60; ++early) {
    bench on;
    auto port = on.sound.open({});
    REQUIRE(port.has_value());
    i2s::completion done[2];
    done_hook ended[2];
    vtr::start_detached(write_into(*port, numbered(on, 0, 50), done[0]), &ended[0]);
    (void)on.sound.poll();
    on.pass(10);
    // The player asks for its next sample when half a frame has gone; the poll begins before that.
    const std::uint32_t before = on.copies.read_address(0);
    while (on.copies.read_address(0) == before)
      on.chip.pass(1);
    on.chip.dma.fail_next(0, true);
    on.chip.pass(frame_cycles / 2 - 40 + early);
    vtr::start_detached(write_into(*port, numbered(on, 50, 9), done[1]), &ended[1]);
    while (!ended[1].done)
      REQUIRE(on.step());
    CHECK(why(done[0]) == error::fault);
    CHECK(done[1].status.has_value());
    CHECK(done[1].discontinuity);
    CHECK_EQ(on.sound.faults(), 1u);
  }
}

TEST_CASE("rp2350 i2s: requests that a cancel left behind end a write, and swap no sides") {
  for (unsigned stale = 1; stale <= 8; ++stale) {
    vtr::io::cancel_source stop;
    const auto by = std::make_unique<three_writes>(300, stop.token());
    by->on.pass(50);
    stop.request_cancel();
    while (!by->ended[0].done)
      REQUIRE(by->on.step());
    by->on.chip.stale = stale;
    REQUIRE(by->to_the_end());
    CHECK_EQ(by->on.chip.stale, 0u);
    CHECK(why(by->done[1]) == error::fault);
    CHECK(by->done[2].status.has_value());
    CHECK(by->done[2].discontinuity);
    const std::vector<heard_run> heard = runs_of(by->on); // empty when a frame's sides are wrong
    REQUIRE(!heard.empty());
    CHECK_EQ(heard.back().first, 600u);
    CHECK_EQ(heard.back().frames, 300u);
  }
}

TEST_CASE("rp2350 i2s: a cancel that is told a wrong place swaps no sides") {
  unsigned faults = 0;
  for (std::uint64_t when = 0; when < 6 * frame_cycles; when += 397) {
    vtr::io::cancel_source stop;
    const auto by = std::make_unique<three_writes>(30, stop.token());
    by->on.chip.dma.read_ahead = 1;
    by->on.chip.pass(when);
    stop.request_cancel();
    REQUIRE(by->to_the_end());
    faults += why(by->done[0]) == error::fault ? 1 : 0;
    CHECK(by->done[1].status.has_value());
    CHECK(by->done[2].status.has_value());
    const std::vector<heard_run> heard = runs_of(by->on);
    REQUIRE(!heard.empty());
    CHECK_EQ(heard.back().frames, 60u);
    CHECK_EQ(heard.back().first, 30u);
  }
  CHECK(faults > 40);
}

TEST_CASE("rp2350 i2s: a FIFO that is left with half a frame ends the write with a fault") {
  bench on;
  auto port = on.sound.open({});
  REQUIRE(port.has_value());
  i2s::completion done, next;
  done_hook ended;
  vtr::start_detached(write_into(*port, numbered(on, 0, 30), done), &ended);
  (void)on.sound.poll();
  while (on.chip.dma.busy(0))
    on.chip.pass(1);
  on.chip.pass(frame_cycles);
  on.chip.pio.s.bus().write<std::uint32_t>(rp::pio::regs_::txf0, 0x7777u); // one sample too many
  const std::uint64_t from = on.chip.pio.cycle;
  while (!ended.done) {
    REQUIRE(on.step());
    REQUIRE(on.chip.pio.cycle - from < 120 * frame_cycles);
  }
  CHECK(why(done) == error::fault);
  on.chip.ear.frames.clear();
  REQUIRE(on.run(write_into(*port, numbered(on, 50, 30), next)));
  CHECK(next.status.has_value());
  CHECK(next.discontinuity);
  const std::vector<heard_run> heard = runs_of(on);
  REQUIRE(heard.size() == 1);
  CHECK_EQ(heard[0].frames, 30u);
}

TEST_CASE("rp2350 i2s: samples that never come end the write, and the next one can play") {
  bench on;
  auto port = on.sound.open({});
  REQUIRE(port.has_value());
  i2s::completion done, next;
  done_hook ended;
  vtr::start_detached(write_into(*port, numbered(on, 0, 100), done), &ended);
  (void)on.sound.poll();
  on.pass(20);
  on.chip.memory_is_slow = true;
  const std::uint64_t from = on.chip.pio.cycle;
  while (!ended.done)
    REQUIRE(on.step());
  CHECK(why(done) == error::fault);
  CHECK(done.discontinuity);
  CHECK(on.chip.pio.cycle - from > 90 * frame_cycles);
  CHECK(on.chip.pio.cycle - from < 120 * frame_cycles);
  on.chip.memory_is_slow = false;
  REQUIRE(on.run(write_into(*port, numbered(on, 200, 9), next)));
  CHECK(next.status.has_value());
  CHECK(next.discontinuity);
}

TEST_CASE("rp2350 i2s: a sound that begins at once after a stop is heard from its first frame") {
  for (std::uint64_t when = 0; when < 5 * frame_cycles; when += 53) {
    const auto by = std::make_unique<three_writes>(6);
    by->on.chip.pass(10 * frame_cycles + when);
    by->port->stop();
    i2s::completion next;
    REQUIRE(by->on.run(write_into(*by->port, numbered(by->on, 1000, 6), next)));
    CHECK(next.status.has_value());
    CHECK(!next.discontinuity);
    const std::vector<heard_run> heard = runs_of(by->on);
    REQUIRE(heard.size() == 2);
    CHECK_EQ(heard[1].first, 1000u);
    CHECK_EQ(heard[1].frames, 6u);
    CHECK_EQ(by->on.chip.ear.stops, 1u);
    CHECK_EQ(by->on.chip.faults(), 0u);
  }
}

TEST_CASE("rp2350 i2s: a DMA that cannot be stopped is a panic, and no lease goes back") {
  for (const bool by_stop : {true, false}) {
    const auto [panicked, text] = vtr::testing::panics_with([by_stop] {
      const auto by = std::make_unique<three_writes>(100);
      by->on.pass(10);
      by->on.chip.dma.abort_steps = ~0u;
      if (by_stop)
        by->port->stop();
      by->on.chip.dma.fail_next(0, true);
      (void)by->to_the_end();
    });
    CHECK(panicked);
    CHECK(text.find("the DMA does not stop") != std::string::npos);
  }
}

TEST_CASE("rp2350 i2s: memory that does not answer in time is a gap that is told") {
  for (std::uint64_t half = 0; half < 2;
       ++half) { // the FIFO runs dry with and without a left sample
    bench on;
    auto port = on.sound.open({});
    REQUIRE(port.has_value());
    i2s::completion done;
    done_hook ended;
    vtr::start_detached(write_into(*port, numbered(on, 0, 100), done), &ended);
    (void)on.sound.poll();
    on.chip.pass(20 * frame_cycles + half * frame_cycles / 2);
    on.chip.memory_is_slow = true;
    for (int frame = 0; frame < 12; ++frame) {
      on.pass(1);
      (void)on.sound.poll();
    }
    on.chip.memory_is_slow = false;
    while (!ended.done)
      REQUIRE(on.step());
    CHECK(done.status.has_value());
    CHECK(done.discontinuity);
    CHECK_EQ(on.sound.gaps(), 1u);
    const std::vector<heard_run> heard = runs_of(on);
    REQUIRE(heard.size() == 2); // both sides are still where they were
    CHECK_EQ(heard[0].frames + heard[1].frames, 100u);
    CHECK(heard[1].silence >= 7);
    CHECK_EQ(on.chip.faults(), 0u);
  }
}

TEST_CASE("rp2350 i2s: the lease of a task that is gone stays until the chip has read it") {
  bench on;
  auto port = on.sound.open({});
  REQUIRE(port.has_value());
  i2s::completion never;
  {
    auto waits = write_into(*port, numbered(on, 0, 50), never);
    waits.handle().resume();
    (void)on.sound.poll();
    on.pass(10);
    CHECK(on.chip.dma.active());
  }
  CHECK_EQ(on.sound.in_flight(), 1u);
  const std::size_t free = on.pool.available();
  while (on.sound.in_flight() != 0)
    REQUIRE(on.step());
  CHECK_EQ(on.pool.available(), free + 1);
  CHECK(!on.chip.dma.active());
}

namespace {
// Three wires that a hand moves, with an ear on them. A bit has 4 cycles, and its data moves as
// the bit clock falls (I2S specification, 3.1 and 3.2).
struct hand_wires {
  rp::testing::i2s_ear ear{16};
  std::uint64_t at = 1000;
  unsigned data_late = 0; // cycles after the fall at which data moves; the clock rises after 2
  void bit(bool data, bool word) {
    using wire = rp::testing::i2s_ear::wire;
    ear.change(at, wire::bit_clock, false);
    if (word != word_)
      ear.change(at, wire::word_clock, word);
    if (data != data_ && data_late < 2)
      ear.change(at + data_late, wire::data, data);
    ear.change(at + 2, wire::bit_clock, true);
    if (data != data_ && data_late >= 2)
      ear.change(at + data_late, wire::data, data);
    data_ = data;
    word_ = word;
    at += 4;
  }
  // The word clock is `early` bits ahead of the samples: 1 in I2S.
  void frame(std::uint32_t both, unsigned early = 1, unsigned bits = 32) {
    for (unsigned n = 0; n < bits; ++n)
      bit(((both >> (31 - n)) & 1u) != 0, (n + early) % 32 >= 16);
  }
  void low(bool word) {
    ear.change(at, rp::testing::i2s_ear::wire::bit_clock, false);
    ear.change(at, rp::testing::i2s_ear::wire::data, false);
    ear.change(at, rp::testing::i2s_ear::wire::word_clock, word);
  }

private:
  bool data_ = false, word_ = false;
};
} // namespace

TEST_CASE("rp2350 i2s: the ear hears a right frame, and tells each fault that is on the wires") {
  constexpr std::uint32_t sample_pair = 0x8001'7ffe;
  const auto third = [](const hand_wires& on) {
    return on.ear.frames.size() < 2 ? 0 : on.ear.frames[1].left | on.ear.frames[1].right >> 16;
  };
  hand_wires good;
  for (int n = 0; n < 4; ++n)
    good.frame(sample_pair);
  CHECK_EQ(third(good), sample_pair);
  CHECK_EQ(good.ear.faults(), 0u);
  good.ear.look(good.at + 8); // the clock stood still for three bits, which is no stop yet
  CHECK_EQ(good.ear.stops, 0u);
  good.low(false);
  good.ear.look(good.at + 40);
  CHECK_EQ(good.ear.stops, 1u);
  CHECK(good.ear.low_at_stop);

  hand_wires left_high;
  left_high.frame(sample_pair);
  left_high.low(true); // the word clock: a constant voltage at the amplifier's input
  left_high.ear.look(left_high.at + 40);
  CHECK_EQ(left_high.ear.stops, 1u);
  CHECK(!left_high.ear.low_at_stop);

  hand_wires not_early; // the samples of the left-justified format
  for (int n = 0; n < 4; ++n)
    not_early.frame(sample_pair, 0);
  CHECK(third(not_early) != sample_pair);

  for (const unsigned late : {2u, 3u}) { // as the clock rises, and while it is high
    hand_wires moves;
    moves.data_late = late;
    for (int n = 0; n < 4; ++n)
      moves.frame(sample_pair);
    CHECK(moves.ear.faults() != 0);
  }
  hand_wires short_slot;
  short_slot.frame(sample_pair);
  short_slot.frame(sample_pair, 1, 31);
  short_slot.frame(sample_pair);
  CHECK_EQ(short_slot.ear.odd_slots, 1u);
}

TEST_CASE("rp2350 i2s: what is another's is not taken") {
  bench on;
  rp::i2s_wiring wires{.sys_hz = sys_hz, .data_pin = 22, .clock_pin = 26};
  {
    auto port = on.sound.open({});
    REQUIRE(port.has_value());
    // The same state machine, then its program's room, then a channel that copies.
    bench::controller_type same(on.pio, on.copies, addresses{&on.chip}, wires);
    CHECK(same.open({}).error() == error::in_use);
    wires.state_machine = 1;
    bench::controller_type same_room(on.pio, on.copies, addresses{&on.chip}, wires);
    CHECK(same_room.open({}).error() == error::in_use);
  }
  rp::dma_config waits;
  waits.read = rp::testing::dma_model::sram_base;
  waits.write = waits.read + 4;
  waits.count = 1;
  waits.treq = rp::dreq::spi0_tx;
  for (const unsigned channel : {0u, 1u}) {
    REQUIRE(on.copies.start(channel, waits).has_value());
    CHECK(on.sound.open({}).error() == error::in_use);
    CHECK(on.copies.abort(static_cast<std::uint16_t>(1u << channel)));
  }
  on.pio.enable(1); // another's program runs on the state machine, and leaves room for this one
  const auto taken = on.sound.open({});
  on.pio.disable(1);
  REQUIRE(!taken);
  CHECK(taken.error() == error::in_use);
  i2s::stream_config other;
  other.format = i2s::format::left_justified;
  CHECK(on.sound.open(other).error() == error::unsupported);
  other = {};
  other.role = i2s::role::target;
  CHECK(on.sound.open(other).error() == error::unsupported);
  auto port = on.sound.open({});
  REQUIRE(port.has_value());
  vtr::lease odd = numbered(on, 0, 4);
  odd.set_region(1, 8); // samples that begin at an odd address
  i2s::completion done;
  REQUIRE(on.run(write_into(*port, std::move(odd), done)));
  CHECK(why(done) == error::invalid_argument);
}
