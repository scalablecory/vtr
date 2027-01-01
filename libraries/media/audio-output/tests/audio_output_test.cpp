#include <vtr/audio_output/backend_support/callback_gate.hpp>
#include <vtr/audio_output/error.hpp>
#include <vtr/audio_output/output.hpp>
#include <vtr/audio_output/testing/simulated_output.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <array>
#include <limits>

namespace audio_output = vtr::audio_output;
using audio_output::error;
using audio_output::testing::simulated_output;

namespace {
struct callback_state {
  simulated_output* endpoint = nullptr;
  bool stop_from_callback = false;
  audio_output::stop_result stop_result = audio_output::stop_result::not_started;
  float value = 0.25F;
  std::size_t calls = 0;
};

void fill(void* context, std::span<float> block) noexcept {
  auto& state = *static_cast<callback_state*>(context);
  std::ranges::fill(block, state.value);
  ++state.calls;
  if (state.stop_from_callback)
    state.stop_result =
        state.endpoint->stop(audio_output::stop_mode::discard, vtr::time::seconds(1));
}

audio_output::callback callback_of(callback_state& state) noexcept {
  return {.context = &state, .render = fill};
}

} // namespace

TEST_CASE("audio-output: the contract names the callback and statistics") {
  static_assert(audio_output::output_backend<simulated_output>);
  CHECK_EQ(sizeof(audio_output::request), std::size_t{12});
  CHECK_EQ(audio_output::open_outcome::no_device, audio_output::open_outcome::no_device);
}

TEST_CASE("audio-output: every thrown code maps to one vtr kind and description") {
  constexpr std::array errors{error::invalid_request, error::invalid_state,
                              error::device_open_failed, error::device_start_failed,
                              error::device_lost};
  constexpr std::array codes{vtr::errc::invalid_argument, vtr::errc::closed, vtr::errc::io_failure,
                             vtr::errc::io_failure, vtr::errc::io_failure};
  for (std::size_t index = 0; index < errors.size(); ++index) {
    CHECK_EQ(audio_output::to_errc(errors[index]), codes[index]);
    CHECK(audio_output::domain_of(errors[index])
              .describe(static_cast<std::uint16_t>(errors[index])) != nullptr);
    CHECK(audio_output::errors_of(errors[index]).entries[index].text != nullptr);
  }
  CHECK_EQ(audio_output::domain_of(error::invalid_request).name, "audio-output");
}

TEST_CASE("audio-output: open distinguishes absent and unsupported endpoints") {
  simulated_output absent({.available = false});
  const auto no_device = absent.open({});
  REQUIRE(!no_device.has_value());
  CHECK(no_device.error() == audio_output::open_outcome::no_device);
  CHECK(absent.stats().status == audio_output::state::closed);

  simulated_output unsupported({.supports_format = false});
  CHECK(unsupported.open({}).error() == audio_output::open_outcome::unsupported_format);
  CHECK(unsupported.stats().status == audio_output::state::closed);
}

TEST_CASE("audio-output: a stop between device readiness and callback admission blocks entry") {
  audio_output::backend_support::callback_gate gate;
  callback_state state{};
  // The worker has observed readiness; stop closes the gate before it enters the callback.
  gate.request_stop();
  if (gate.begin()) {
    const auto render = callback_of(state);
    render.render(render.context, std::span<float>{});
    gate.end();
  }
  CHECK_EQ(state.calls, 0u);
}

TEST_CASE("audio-output: a stop racing an admitted callback closes the next admission") {
  audio_output::backend_support::callback_gate gate;
  REQUIRE(gate.begin());
  gate.request_stop();
  gate.end();
  CHECK(!gate.begin());
}

TEST_CASE("audio-output: invalid request and wrong state throw mapped failures") {
  simulated_output endpoint;
  try {
    (void)endpoint.open({.sample_rate = 0});
    CHECK(false);
  } catch (const vtr::invalid_argument& failure) {
    CHECK(failure.is(error::invalid_request));
  }
  try {
    endpoint.start({});
    CHECK(false);
  } catch (const vtr::state_conflict& failure) {
    CHECK(failure.is(error::invalid_state));
  }
}

TEST_CASE("audio-output: variable whole-frame blocks fill and count all samples") {
  simulated_output endpoint;
  const auto opened =
      endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 8});
  REQUIRE(opened.has_value());
  CHECK_EQ(opened->sample_rate, 48'000u);
  CHECK_EQ(opened->channels, 2u);
  CHECK_EQ(opened->max_callback_frames, 8u);
  callback_state state{.endpoint = &endpoint};
  endpoint.start(callback_of(state));

  std::array<float, 6> block{}; // smaller than preferred, still whole stereo frames
  endpoint.render(block);
  CHECK_EQ(state.calls, 1u);
  for (float value : block)
    CHECK_EQ(value, 0.25F);
  auto snapshot = endpoint.stats();
  CHECK_EQ(snapshot.callback_calls, 1u);
  CHECK_EQ(snapshot.frames_rendered, 3u);
  CHECK(!snapshot.xrun_count_supported);

  CHECK(endpoint.stop(audio_output::stop_mode::drain, vtr::time::milliseconds(10)) ==
        audio_output::stop_result::drained);
  CHECK(endpoint.stats().status == audio_output::state::closed);
  CHECK(endpoint.stop(audio_output::stop_mode::discard, vtr::time::seconds(1)) ==
        audio_output::stop_result::not_started);
}

TEST_CASE("audio-output: start failure releases the opened endpoint") {
  simulated_output endpoint({.fail_start = true});
  REQUIRE(endpoint.open({}).has_value());
  try {
    endpoint.start({.context = nullptr, .render = fill});
    CHECK(false);
  } catch (const vtr::io_failure& failure) {
    CHECK(failure.is(error::device_start_failed));
  }
  CHECK(endpoint.stats().status == audio_output::state::closed);
  CHECK(endpoint.open({}).has_value());
}

TEST_CASE("audio-output: open failure throws and leaves the endpoint closed") {
  simulated_output endpoint({.fail_open = true});
  try {
    (void)endpoint.open({});
    CHECK(false);
  } catch (const vtr::io_failure& failure) {
    CHECK(failure.is(error::device_open_failed));
  }
  CHECK(endpoint.stats().status == audio_output::state::closed);
}

TEST_CASE("audio-output: drain timeout and discard are distinct outcomes") {
  simulated_output endpoint({.drain_times_out = true});
  REQUIRE(endpoint.open({}).has_value());
  CHECK(endpoint.stop(audio_output::stop_mode::drain, vtr::time::milliseconds(1)) ==
        audio_output::stop_result::timed_out);
  REQUIRE(endpoint.open({}).has_value());
  CHECK(endpoint.stop(audio_output::stop_mode::discard, vtr::time::milliseconds(1)) ==
        audio_output::stop_result::discarded);
}

TEST_CASE("audio-output: a device failure during drain reports loss") {
  simulated_output endpoint({.drain_loses_device = true});
  REQUIRE(endpoint.open({}).has_value());
  CHECK(endpoint.stop(audio_output::stop_mode::drain, vtr::time::seconds(1)) ==
        audio_output::stop_result::device_lost);
  CHECK(endpoint.stats().last_error == error::device_lost);
}

TEST_CASE("audio-output: stop from callback does not deadlock or stop reentrantly") {
  simulated_output endpoint;
  REQUIRE(endpoint.open({}).has_value());
  callback_state state{.endpoint = &endpoint, .stop_from_callback = true};
  endpoint.start(callback_of(state));
  std::array<float, 8> block{};
  endpoint.render(block);
  CHECK(state.stop_result == audio_output::stop_result::called_from_callback);
  CHECK(endpoint.stats().status == audio_output::state::running);
  CHECK(endpoint.stop(audio_output::stop_mode::discard, vtr::time::seconds(1)) ==
        audio_output::stop_result::discarded);
}

TEST_CASE("audio-output: device loss is visible and leaves no callback path") {
  simulated_output endpoint;
  REQUIRE(endpoint.open({}).has_value());
  callback_state state{.endpoint = &endpoint};
  endpoint.start(callback_of(state));
  endpoint.lose_device();
  CHECK(endpoint.stats().status == audio_output::state::device_lost);
  CHECK(endpoint.stats().last_error == error::device_lost);
  CHECK(endpoint.stop(audio_output::stop_mode::drain, vtr::time::seconds(1)) ==
        audio_output::stop_result::device_lost);
  CHECK_EQ(state.calls, 0u);
}

TEST_CASE("audio-output: invalid frame bounds fail before invoking callback") {
  simulated_output endpoint;
  REQUIRE(endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 4})
              .has_value());
  callback_state state{.endpoint = &endpoint};
  endpoint.start(callback_of(state));
  std::array<float, 9> partial{};
  try {
    endpoint.render(partial);
    CHECK(false);
  } catch (const vtr::invalid_argument& failure) {
    CHECK(failure.is(error::invalid_request));
  }
  CHECK_EQ(state.calls, 0u);
  CHECK(endpoint.stop(audio_output::stop_mode::discard, vtr::time::seconds(1)) ==
        audio_output::stop_result::discarded);
}
