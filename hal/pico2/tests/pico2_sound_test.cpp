// `i2s_out` on the simulated Pico 2: what an amplifier at its pins hears is what the program made,
// and each way in which a program can end leaves it silent, with no DMA channel at work.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/i2s/stream.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/panic_lamp.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/rp2350/earlier_program.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace pico = vtr::pico2;
namespace i2s = vtr::i2s;
namespace rp = vtr::rp2350;
using pico::testing::sim_pico;
using namespace vtr::time;

namespace {

constexpr auto speaker = pico::i2s_out<20, 18>;
constexpr std::int64_t half_ns = 2'000'000; // of `memory`: 96 frames
using memory_type = std::array<std::byte, i2s::bytes_for(milliseconds(4), speaker.form)>;

// A sound of numbered frames, a number at the left and its complement at the right, so that each
// is known when it is heard. `meanwhile` runs in the function that makes a block.
struct numbers {
  std::uint32_t next = 1;
  unsigned blocks = 0, told_gaps = 0;
  vtr::io::cancel_source end;

  vtr::task<i2s::error> play(i2s::output auto& port, std::span<std::byte> memory, unsigned most,
                             auto meanwhile) {
    co_return co_await i2s::play(
        port, memory,
        [this, most, meanwhile](i2s::frames block) {
          told_gaps += block.after_gap() ? 1 : 0;
          for (i2s::stereo& frame : block) {
            frame = {static_cast<std::int32_t>(next << 16), static_cast<std::int32_t>(~next << 16)};
            ++next;
          }
          meanwhile();
          if (++blocks == most)
            end.request_cancel();
        },
        end.token());
  }
};
constexpr auto nothing = [] {};
// Ten blocks: the tenth is made when the eighth has left the memory, and ends the sound. Up to
// four frames of the eighth are still on their way then, and one that the ear has not whole.
constexpr std::uint32_t on_the_way = 6, heard_of_ten = 8 * 96 - on_the_way;

// What was heard: how many numbered frames, whether each came once and in order, and how often
// there was silence in between.
struct hearing {
  std::uint32_t frames = 0;
  unsigned silences = 0;
  bool in_order = true;
};
hearing listen_to(const sim_pico& board) {
  hearing out;
  bool silent = false;
  for (const auto& frame : board.sound.heard()) {
    if (frame.silent()) {
      silent = true;
      continue;
    }
    ++out.frames;
    out.in_order = out.in_order && frame.left >> 16 == out.frames % 65536 &&
                   frame.right >> 16 == (~out.frames & 0xffffu);
    out.silences += silent && out.frames > 1 ? 1 : 0;
    silent = false;
  }
  return out;
}
bool wires_low(const sim_pico& board) {
  return !board.sound.level(20) && !board.sound.level(18) && !board.sound.level(19) &&
         board.sound.driven(20) && board.sound.driven(18) && board.sound.driven(19);
}
bool quiet(const sim_pico& board) { return wires_low(board) && !board.sound.dma.active(); }

// Two frames of it, while nobody does anything.
void pass_time(sim_pico& board) {
  const duration from = board.now();
  while (board.now().ns - from.ns < 42'000)
    (void)board.chip().at(rp::base::resets).read<std::uint32_t>(0);
}
vtr::task<void> pause(auto& time, duration length) { co_await time.sleep_for(length); }

// Starts a sound that goes on for ever, and comes back in the middle of it. The task is still
// playing then, and is the caller's.
[[nodiscard]] vtr::task<i2s::error> play_for(auto& computer, auto& sound, numbers& what,
                                             memory_type& memory, duration length) {
  auto playing = what.play(sound, memory, 0, nothing);
  playing.handle().resume();
  computer.run(pause(computer.time(), length));
  return playing;
}

vtr::task<void> stop_after(auto& time, auto& sound, sim_pico& board) {
  co_await time.sleep_for(microseconds(20'345));
  sound.stop();
  CHECK(quiet(board));
}
vtr::task<i2s::error> play_until(auto& time, auto& sound, numbers& one, memory_type& memory,
                                 sim_pico& board) {
  co_return std::get<0>(
      co_await vtr::when_all(one.play(sound, memory, 0, nothing), stop_after(time, sound, board)));
}

} // namespace

TEST_CASE("pico sound: the wires are low, and no clock runs, until something is played") {
  sim_pico board;
  board.sound.connect(20, 18);
  pico::basic_computer computer(board.chip(), speaker);
  auto [sound] = computer.start();
  computer.run(pause(computer.time(), milliseconds(5)));
  CHECK(quiet(board));
  CHECK_EQ(board.sound.ear().word_edges, 0u);
  CHECK_EQ(sound.frame_rate(), 48'000u);
  CHECK_EQ(sound.gaps(), 0u);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico sound: what the program makes is what the amplifier hears, bit by bit") {
  static memory_type memory;
  sim_pico board;
  board.sound.connect(20, 18);
  pico::basic_computer computer(board.chip(), speaker);
  auto [sound] = computer.start();
  numbers one;
  CHECK(computer.run(one.play(sound, memory, 100, nothing)) == i2s::error::canceled);
  sound.stop();
  const hearing heard = listen_to(board);
  CHECK(heard.in_order);
  CHECK_EQ(heard.silences, 0u);
  CHECK(heard.frames >= 97 * 96u); // what the end left was taken back
  CHECK_EQ(sound.gaps(), 0u);
  CHECK(quiet(board));
  CHECK(board.sound.ear().longest - board.sound.ear().shortest <= 1);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico sound: a program that is late is heard as silence, and is told each time") {
  unsigned gaps = 0, good = 0;
  for (std::uint64_t seed = 1; seed <= 10; ++seed) {
    static memory_type memory;
    sim_pico board;
    board.access_ns = 1'000; // the wait below asks the timer again and again: a quick test
    board.sound.connect(20, 18);
    pico::basic_computer computer(board.chip(), speaker);
    auto [sound] = computer.start();
    vtr::random::seeded_source dice(seed);
    numbers one;
    const auto late = [&] {
      std::array<std::byte, 2> raw{};
      (void)dice.fill(raw);
      const unsigned drawn =
          std::to_integer<unsigned>(raw[0]) << 8 | std::to_integer<unsigned>(raw[1]);
      computer.clock().wait_us(drawn % 4 == 0 ? drawn % 5'000 : drawn % 1'500);
    };
    CHECK(computer.run(one.play(sound, memory, 30, late)) == i2s::error::canceled);
    computer.run(pause(computer.time(), milliseconds(5)));
    const hearing heard = listen_to(board);
    CHECK(heard.in_order);
    CHECK_EQ(heard.silences, sound.gaps());
    CHECK(one.told_gaps <= sound.gaps()); // the last may have had no block after it
    CHECK(one.told_gaps + 2 >= sound.gaps());
    CHECK_EQ(board.faults(), 0u);
    gaps += heard.silences;
    good += one.blocks - heard.silences;
  }
  CHECK(gaps > 12);
  CHECK(good > 100);
}

TEST_CASE("pico sound: a line of text fits into a half of the sound, a page does not") {
  // 20 ms of memory, as in the guide. The port keeps 32 characters, each more takes 87 us.
  static std::array<std::byte, i2s::bytes_for(milliseconds(20), speaker.form)> memory;
  struct row {
    unsigned characters;
    bool gap;
  };
  for (const row each :
       {row{20, false}, row{100, false}, row{140, false}, row{155, true}, row{300, true}}) {
    sim_pico board;
    board.access_ns = 200; // `say` asks the port again and again: a quick test
    board.sound.connect(20, 18);
    pico::basic_computer computer(board.chip(), speaker, pico::text<0>);
    auto [sound, text] = computer.start();
    const std::string line(each.characters - 2, 'x'); // and the end of the line
    numbers one;
    const auto say = [&] {
      if (one.blocks == 6)
        pico::say(line.c_str());
    };
    CHECK(computer.run(one.play(sound, memory, 12, say)) == i2s::error::canceled);
    const hearing heard = listen_to(board);
    CHECK(heard.in_order);
    CHECK_EQ(heard.silences, each.gap ? 1u : 0u);
    CHECK_EQ(sound.gaps(), each.gap ? 1u : 0u);
    CHECK_EQ(board.heard(0), line + "\r\n");
    CHECK_EQ(board.faults(), 0u);
  }
}

TEST_CASE("pico sound: stop() in the middle is silence at once, and the next sound begins anew") {
  static memory_type memory;
  sim_pico board;
  board.sound.connect(20, 18);
  pico::basic_computer computer(board.chip(), speaker);
  auto [sound] = computer.start();
  numbers one;
  CHECK(computer.run(play_until(computer.time(), sound, one, memory, board)) ==
        i2s::error::stopped);
  CHECK(listen_to(board).in_order);
  const std::uint64_t edges = board.sound.ear().word_edges;
  computer.run(pause(computer.time(), milliseconds(3)));
  CHECK_EQ(board.sound.ear().word_edges, edges);
  CHECK_EQ(board.sound.ear().stops, 1u);

  board.sound.forget_heard();
  numbers two;
  CHECK(computer.run(two.play(sound, memory, 10, nothing)) == i2s::error::canceled);
  const hearing heard = listen_to(board);
  CHECK(heard.in_order);
  CHECK(heard.frames >= heard_of_ten);
  CHECK_EQ(heard.silences, 0u);
  CHECK_EQ(sound.gaps(), 0u);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico sound: when the computer ends in the middle, the chip reads the memory no more") {
  for (int instant = 0; instant < 30; ++instant) {
    sim_pico board;
    board.sound.connect(20, 18);
    // A sanitizer sees a channel that still reads it.
    auto memory = std::make_unique<memory_type>();
    numbers one;
    {
      pico::basic_computer computer(board.chip(), speaker);
      auto [sound] = computer.start();
      const auto playing =
          play_for(computer, sound, one, *memory, microseconds(5'000 + 77 * instant));
      CHECK(board.sound.dma.active());
    }
    CHECK(quiet(board));
    memory.reset();
    pass_time(board);
    CHECK(listen_to(board).in_order);
    // The pins go to rest one after the other: the data may fall while the last bit clock is high.
    const unsigned last_bit = board.sound.ear().moved_high;
    CHECK(last_bit <= 1);
    CHECK_EQ(board.faults(), last_bit);
  }
}

TEST_CASE("pico sound: a panic in the middle is silence before its first word") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static memory_type memory;
        static sim_pico board;
        board.sound.connect(20, 18);
        static pico::basic_computer computer(board.chip(), speaker);
        auto [sound] = computer.start();
        static numbers one;
        const auto playing = play_for(computer, sound, one, memory, microseconds(7'123));
        static const std::size_t before = board.sound.heard().size();
        if (before < 200 || !listen_to(board).in_order)
          return false;
        // Nobody stops the channels: they end with what was queued, two halves at the most.
        board.at(board.now() + microseconds(20), [] {
          if (!wires_low(board) || board.sound.heard().size() > before + 1)
            std::_Exit(1);
          board.access_ns = 1'000'000; // the lamp blinks slowly: a quick test
        });
        board.at(board.now() + nanoseconds(2 * half_ns + 100'000), [] {
          std::_Exit(quiet(board) && board.sound.heard().size() <= before + 1 ? 0 : 2);
        });
        pico::show_panic(board.chip());
        return false;
      },
      20));
}

static void end_earlier(sim_pico& board) {
  const auto chip = board.chip();
  rp::end_earlier_program<sim_pico::registers>(
      {.resets = chip.at(rp::base::resets),
       .psm = chip.at(rp::base::psm),
       .watchdog = chip.at(rp::base::watchdog),
       .powman = chip.at(rp::base::powman),
       .clocks = chip.at(rp::base::clocks),
       .pins = {chip.at(rp::base::io_bank0), chip.at(rp::base::pads_bank0),
                chip.at(rp::base::sio)}},
      {speaker.drives, 0});
}

TEST_CASE("pico sound: after a watchdog's or a debugger's restart it is silent, and can play") {
  for (const bool watchdog : {true, false})
    for (int instant = 0; instant < 12; ++instant) {
      static memory_type memory;
      sim_pico board;
      board.sound.connect(20, 18);
      numbers one;
      // Never destroyed: nobody runs the end of a program that a reset ends.
      using computer_type = decltype(pico::basic_computer(board.chip(), speaker));
      alignas(computer_type) std::byte room[sizeof(computer_type)];
      auto* const earlier = ::new (static_cast<void*>(room)) computer_type(board.chip(), speaker);
      auto [sound] = earlier->start();
      const auto playing =
          play_for(*earlier, sound, one, memory, microseconds(5'000 + 131 * instant));
      const std::size_t before = board.sound.heard().size();
      if (watchdog) {
        board.restart_by_watchdog();
        CHECK(!board.sound.dma.active());
        // Each wire stands at what it had. An amplifier without its clock is silent.
        const std::uint64_t edges = board.sound.ear().word_edges;
        pass_time(board);
        CHECK_EQ(board.sound.ear().word_edges, edges);
      }
      end_earlier(board);
      CHECK(quiet(board));
      CHECK(board.sound.heard().size() <= before + 1);

      board.sound.forget_heard();
      numbers two;
      pico::basic_computer computer(board.chip(), speaker);
      auto [again] = computer.start();
      CHECK(computer.run(two.play(again, memory, 6, nothing)) == i2s::error::canceled);
      const hearing heard = listen_to(board);
      CHECK(heard.in_order);
      CHECK(heard.frames >= 4 * 96 - on_the_way);
      CHECK_EQ(board.in_reset + board.unknown, 0u);
    }
}

TEST_CASE(
    "pico sound: a later part that does not start leaves it silent, and the next start plays") {
  static memory_type memory;
  sim_pico board;
  board.sound.connect(20, 18);
  pico::basic_computer computer(board.chip(), speaker, pico::watchdog);
  board.ticks.watchdog.dead = true;
  bool told = false;
  try {
    (void)computer.start();
  } catch (const vtr::io_failure& e) {
    told = e.is(pico::watchdog_error::no_tick);
  }
  CHECK(told);
  CHECK(quiet(board));
  board.ticks.watchdog.dead = false;
  auto [sound, dog] = computer.start();
  numbers one;
  CHECK(computer.run(one.play(sound, memory, 10, nothing)) == i2s::error::canceled);
  CHECK(listen_to(board).in_order);
  CHECK(listen_to(board).frames >= heard_of_ten);
  CHECK_EQ(board.faults(), 0u);
}

namespace {
// Plays numbers in another form or at other pins, and compares what was heard, bit by bit.
template <class Out>
void plays_with(Out out, unsigned data, unsigned clock, unsigned slot, unsigned bits,
                std::uint32_t rate) {
  static std::array<std::byte, i2s::bytes_for(milliseconds(4), Out::form)> memory;
  sim_pico board;
  board.sound.connect(data, clock, slot);
  pico::basic_computer computer(board.chip(), out);
  auto [sound] = computer.start();
  CHECK_EQ(sound.frame_rate(), rate);
  vtr::io::cancel_source end;
  unsigned blocks = 0;
  const auto numbered = [](std::uint32_t n) -> i2s::stereo {
    const std::uint32_t all_bits = n * 0x0123'4567u;
    return {static_cast<std::int32_t>(all_bits), static_cast<std::int32_t>(~all_bits)};
  };
  std::uint32_t next = 0;
  const auto fill = [&](i2s::frames block) {
    for (i2s::stereo& frame : block)
      frame = numbered(++next);
    if (++blocks == 10)
      end.request_cancel();
  };
  CHECK(computer.run(i2s::play(sound, memory, fill, end.token())) == i2s::error::canceled);
  bool good = true;
  std::uint32_t heard = 0;
  for (const auto& frame : board.sound.heard()) {
    if (frame.silent())
      continue;
    const i2s::stereo made = numbered(++heard);
    good = good && frame.sample(frame.left, bits) == made.left >> (32 - bits) &&
           frame.sample(frame.right, bits) == made.right >> (32 - bits);
  }
  CHECK(good);
  CHECK(heard >= rate * 16 / 1000 - on_the_way);
  CHECK_EQ(board.faults(), 0u);
}
} // namespace

TEST_CASE("pico sound: other pins, rates and widths") {
  plays_with(pico::i2s_out<9, 10>, 9, 10, 16, 16, 48'000);
  plays_with(pico::i2s_out<28, 26, 44'100>, 28, 26, 16, 16, 44'098);
  plays_with(pico::i2s_out<0, 1, 48'000, 24>, 0, 1, 32, 24, 48'000);
  plays_with(pico::i2s_out<17, 21, 96'000, 32>, 17, 21, 32, 32, 95'969);
}

TEST_CASE("pico sound: a list has one of them, and it shares neither its pins nor PIO0") {
  using one = decltype(pico::i2s_out<20, 18>);
  using other = decltype(pico::i2s_out<12, 10>);
  CHECK(!pico::detail::one_sounds<one, decltype(pico::led), other>());
  CHECK(pico::detail::one_sounds<decltype(pico::led), other>());
  CHECK(!pico::detail::apart(one::blocks, other::blocks));
  CHECK(!pico::detail::apart(one::pins, pico::pin_bit<18>()));
  CHECK(!pico::detail::apart(one::pins, pico::pin_bit<19>()));
  CHECK(!pico::detail::apart(one::pins, pico::pin_bit<20>()));
  CHECK(pico::detail::apart(one::pins, pico::pin_bit<17>() | pico::pin_bit<21>()));
  CHECK_EQ(one::rests_high, 0u);
}

TEST_CASE("pico sound: a sleep that only a silent sound would go on through is told as endless") {
  const auto [died, said] = vtr::testing::panics_with([] {
    static memory_type memory;
    sim_pico board;
    pico::basic_computer computer(board.chip(), speaker);
    auto [sound] = computer.start();
    numbers one;
    (void)computer.run(one.play(sound, memory, 3, nothing));
    computer.wait(instant::max()); // the clocks run, with zeros, and nothing will come
    computer.poll();
    computer.wait(instant::max());
    computer.poll();
    computer.wait(instant::max());
  });
  CHECK(died);
  CHECK(said.find("sleeps for ever") != std::string::npos);
}
