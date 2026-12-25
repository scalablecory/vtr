// Knobs turned by one thread while another plays (vtr/audio_effect/detail/newest.hpp and
// running.hpp). ThreadSanitizer, in the preset linux-tsan, watches both.
#include "fixture.hpp"
#include <atomic>
#include <thread>
#include <vtr/testing/testing.hpp>

using namespace audio_effect_test;
namespace fx = vtr::audio_effect;

TEST_CASE("newest: the reader sees whole values, in order, and the last one in the end") {
  struct pair {
    unsigned a = 0, b = 0;
  };
  constexpr unsigned most = 200'000;
  fx::detail::newest<pair> value{pair{}};
  CHECK(value.take() == nullptr);
  std::thread writer([&] {
    for (unsigned i = 1; i <= most; ++i)
      value.put({i, ~i});
  });
  unsigned last = 0, torn = 0, back = 0;
  while (last != most) {
    if (const pair* now = value.take()) {
      torn += now->a != ~now->b;
      back += now->a <= last;
      last = now->a;
    } else {
      std::this_thread::yield();
    }
  }
  writer.join();
  CHECK_EQ(torn, 0u);
  CHECK_EQ(back, 0u);
  CHECK(value.take() == nullptr);
}

TEST_CASE("newest: a value that nobody came for is replaced by the next") {
  fx::detail::newest<int> value{0};
  for (int i = 1; i <= 5; ++i)
    value.put(i);
  const int* now = value.take();
  REQUIRE(now != nullptr);
  CHECK_EQ(*now, 5);
  value.put(6);
  value.put(7);
  CHECK_EQ(*now, 5); // the reader's until it asks again
  now = value.take();
  REQUIRE(now != nullptr);
  CHECK_EQ(*now, 7);
  CHECK(value.take() == nullptr); // an older value does not come after it
}

TEST_CASE("running: knobs turn on another thread while the sound goes on") {
  fx::running<tint> effect({48000, 2});
  std::atomic<bool> done{false};
  std::atomic<unsigned> refused{0};
  std::thread hand([&] {
    for (int i = 0; i < 2000; ++i)
      refused += effect
                     .turn({.knobs = {.louder = i % 12 - 6.0, .thin = i % 3 == 0},
                            .strength = i % 5 / 4.0,
                            .on = i % 7 != 0})
                     .has_value();
    refused += effect.turn({.strength = 0}).has_value();
    done = true;
  });
  const auto in = noise(960);
  float most = 0;
  unsigned blocks = 0;
  for (; !done || blocks < 100; ++blocks) {
    auto block = in;
    effect.process(block);
    most = std::max(most, peak(block));
  }
  hand.join();
  CHECK_EQ(refused.load(), 0u);
  CHECK(most < 2.0F);
  for (int i = 0; i < 10; ++i) {
    auto block = in;
    effect.process(block);
    if (i > 5)
      CHECK(block == in); // the last turn holds
  }
}
