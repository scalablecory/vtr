#include <vtr/audio_linux/output.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>

namespace audio_output = vtr::audio_output;

namespace {
struct callback_state {
  std::atomic<std::uint64_t> calls{0};
};

void fill(void* context, std::span<float> block) noexcept {
  std::ranges::fill(block, 0.0F);
  auto& state = *static_cast<callback_state*>(context);
  state.calls.fetch_add(1, std::memory_order_relaxed);
}
} // namespace

TEST_CASE("audio-linux: ALSA null endpoint negotiates and drains the configured path") {
  vtr::audio_linux::output endpoint;
  const auto opened =
      endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 480});
  REQUIRE(opened.has_value());
  CHECK_EQ(opened->sample_rate, 48'000u);
  CHECK_EQ(opened->channels, 2u);
  CHECK(opened->max_callback_frames > 0);

  callback_state state{};
  endpoint.start({.context = &state, .render = fill});
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
  while (state.calls.load(std::memory_order_relaxed) == 0 &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(state.calls.load(std::memory_order_relaxed) > 0);

  const auto stopped = endpoint.stop(audio_output::stop_mode::drain, vtr::time::milliseconds(250));
  CHECK(stopped == audio_output::stop_result::drained ||
        stopped == audio_output::stop_result::timed_out);
  const auto result = endpoint.stats();
  CHECK(result.status == audio_output::state::closed);
  CHECK(result.callback_calls > 0);
  CHECK(result.frames_rendered >= result.callback_calls);
  CHECK(result.xrun_count_supported);
}

TEST_CASE("audio-linux: opening an unstarted endpoint closes it on stop") {
  vtr::audio_linux::output endpoint;
  REQUIRE(
      endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 240})
          .has_value());
  CHECK(endpoint.stop(audio_output::stop_mode::discard, vtr::time::seconds(1)) ==
        audio_output::stop_result::discarded);
  CHECK(endpoint.stats().status == audio_output::state::closed);
}
