#include "../src/windows.hpp"

#include <vtr/testing/testing.hpp>

namespace {
using namespace vtr::audio_output;
using namespace vtr::audio_output::windows::detail;

// A deterministic endpoint for exercising the public lifecycle expectations without a
// physical device. These switches model observed WASAPI outcomes; they do not replace a
// Windows integration run of the real COM endpoint.
struct endpoint_model {
  bool fail_start = false;
  bool removed = false;
  bool drain_stuck = false;
  bool callback_in_flight = false;
  bool resources_held = false;
  state status = state::closed;

  void opened() {
    resources_held = true;
    status = state::open;
  }
  bool start() {
    if (fail_start || removed) {
      resources_held = false;
      status = state::closed;
      return false;
    }
    if (status != state::open)
      return false;
    status = state::running;
    callback_in_flight = true;
    return true;
  }
  stop_result stop(stop_mode mode) {
    if (removed) {
      status = state::device_lost;
      callback_in_flight = false;
      resources_held = false;
      return stop_result::device_lost;
    }
    if (mode == stop_mode::drain && drain_stuck) {
      status = state::open;
      callback_in_flight = false;
      return stop_result::timed_out;
    }
    status = state::closed;
    callback_in_flight = false;
    resources_held = false;
    return mode == stop_mode::drain ? stop_result::drained : stop_result::discarded;
  }
};

TEST_CASE("audio-windows: accepts only exact float32 mix formats") {
  WAVEFORMATEX format{};
  format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
  format.nChannels = 2;
  format.nSamplesPerSec = 48'000;
  format.wBitsPerSample = 32;
  format.nBlockAlign = 8;
  request requested{48'000, 2, 480};
  CHECK(is_float32(format));
  CHECK(exact_mix_format(format, requested));
  requested.sample_rate = 44'100;
  CHECK(!exact_mix_format(format, requested));
  requested.sample_rate = 48'000;
  requested.channels = 1;
  CHECK(!exact_mix_format(format, requested));
  format.wBitsPerSample = 16;
  CHECK(!is_float32(format));
}

TEST_CASE("audio-windows: accepts extensible float32 and rejects integer subformats") {
  WAVEFORMATEXTENSIBLE format{};
  format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
  format.Format.cbSize = 22;
  format.Format.nChannels = 2;
  format.Format.nSamplesPerSec = 48'000;
  format.Format.wBitsPerSample = 32;
  format.Format.nBlockAlign = 8;
  format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
  CHECK(is_float32(format.Format));
  format.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
  CHECK(!is_float32(format.Format));
}

TEST_CASE("audio-windows: default notifications watch only the opened console endpoint") {
  HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  REQUIRE(wake != nullptr);
  auto* listener = new endpoint_notifications(wake, L"opened-endpoint");
  CHECK(listener->OnDefaultDeviceChanged(eRender, eCommunications, L"other-endpoint") == S_OK);
  CHECK(!listener->lost());
  CHECK(listener->OnDefaultDeviceChanged(eRender, eConsole, L"opened-endpoint") == S_OK);
  CHECK(!listener->lost());
  CHECK(listener->OnDefaultDeviceChanged(eRender, eConsole, L"other-endpoint") == S_OK);
  CHECK(listener->lost());
  listener->Release();
  CloseHandle(wake);
}

TEST_CASE("audio-windows: endpoint model covers start failure, removal and callback join") {
  endpoint_model device;
  device.opened();
  device.fail_start = true;
  CHECK(!device.start());
  CHECK(device.status == state::closed);
  CHECK(!device.resources_held);

  device.fail_start = false;
  device.removed = true;
  CHECK(!device.start());
  CHECK(device.status == state::closed);
  CHECK(!device.resources_held);

  device.removed = false;
  device.opened();
  CHECK(device.start());
  CHECK(device.callback_in_flight);
  CHECK(device.stop(stop_mode::discard) == stop_result::discarded);
  CHECK(!device.callback_in_flight);

  device.opened();
  CHECK(device.start());
  device.removed = true;
  device.status = state::device_lost; // endpoint notification wakes the render wait
  CHECK(device.stop(stop_mode::drain) == stop_result::device_lost);
  CHECK(device.status == state::device_lost);
  CHECK(!device.callback_in_flight);
}

TEST_CASE("audio-windows: endpoint model bounds a stuck drain and permits reopen") {
  endpoint_model device;
  device.opened();
  CHECK(device.start());
  device.drain_stuck = true;
  CHECK(device.stop(stop_mode::drain) == stop_result::timed_out);
  CHECK(!device.callback_in_flight);
  CHECK(device.status == state::open);
  device.drain_stuck = false;
  CHECK(device.start());
  CHECK(device.stop(stop_mode::discard) == stop_result::discarded);
  CHECK(device.status == state::closed);
}
} // namespace
