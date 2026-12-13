#include "meter.hpp"
#include <limits>
#include <type_traits>
#include <vtr/audio_process/serial.hpp>
#include <vtr/testing/testing.hpp>
namespace {
struct source {
  std::span<const std::byte> remaining;
  unsigned calls = 0;
  std::expected<std::size_t, int> read(std::span<std::byte> out) {
    REQUIRE(++calls < 100);
    const auto count = std::min(out.size(), remaining.size());
    std::copy_n(remaining.begin(), count, out.begin());
    remaining = remaining.subspan(count);
    return count;
  }
};
struct sink {
  std::array<std::byte, 128> data{};
  std::size_t count = 0;
  std::expected<std::size_t, int> write(std::span<const std::byte> input) {
    if (input.size() > data.size() - count)
      return std::unexpected(1);
    std::copy(input.begin(), input.end(), data.begin() + static_cast<std::ptrdiff_t>(count));
    count += input.size();
    return input.size();
  }
};
struct workspace {
  std::array<float, 256> samples{};
  std::array<std::byte, 2048> bytes{};
  std::array<double, 1> scratch{};
  wav_app::workspace view() { return {{}, scratch, samples, bytes}; }
};
std::array<std::byte, 46> file() {
  std::array<std::byte, 46> out{};
  REQUIRE(vtr::wav::write_header({vtr::wav::format::pcm_s16, 1, 48000}, 1, out));
  return out;
}
using inner = vtr::audio_process::serial_stage<vtr::contour::dynamics_stage, 2>;
using outer = vtr::audio_process::serial_stage<inner, 2>;
struct rejecting_nested_stage {
  using fault_detail = outer::fault_detail;
  std::expected<void, fault_detail> validate(std::size_t) const { return {}; }
  std::optional<fault_detail> alias_fault(const void*, std::size_t) const { return std::nullopt; }
  void reset() {}
  fault_detail last_fault() const {
    return {1, {1, {vtr::audio_dynamics::error::invalid_state, 0, 0}}};
  }
  std::expected<void, vtr::audio_process::fault> process(std::span<double>) {
    return std::unexpected(vtr::audio_process::fault{vtr::audio_process::error::stage_failure});
  }
};
std::size_t expected_float_header_size(vtr::wav::description format) {
  format.encoding = vtr::wav::format::float32;
  std::array<std::byte, 80> header{};
  const auto result = vtr::wav::write_header(format, 1, header);
  REQUIRE(result);
  return *result;
}
} // namespace
TEST_CASE("contour-wav: observer rejection stops before encoding audio with named origin") {
  const auto bytes = file();
  source input{bytes};
  sink output;
  workspace work;
  const auto header = wav_app::inspect(input);
  REQUIRE(header);
  unsigned calls = 0;
  auto observer = [&](std::span<const float> samples) -> std::expected<void, wav_app::failure> {
    ++calls;
    CHECK(samples.size() == 1);
    wav_app::failure f{wav_app::error::process};
    f.source = wav_app::origin::observer;
    return std::unexpected(f);
  };
  const auto r = wav_app::render_with_stage(input, output, *header, {}, {}, work.view(),
                                            vtr::audio_process::no_stage{}, observer);
  static_assert(std::is_same_v<typename decltype(r)::error_type, wav_app::failure>);
  REQUIRE(!r);
  CHECK(r.error().source == wav_app::origin::observer && calls == 1);
  CHECK(output.count == expected_float_header_size(header->info()));
}
TEST_CASE("contour-wav: selected render failure retains full nested cause tree by value") {
  const auto bytes = file();
  source input{bytes};
  sink output;
  workspace work;
  const auto header = wav_app::inspect(input);
  REQUIRE(header);
  const auto r = wav_app::render_with_stage(input, output, *header, {}, {}, work.view(),
                                            rejecting_nested_stage{});
  REQUIRE(!r);
  REQUIRE(r.error().stage_detail);
  REQUIRE(r.error().dynamics);
  const auto& detail = *r.error().stage_detail;
  CHECK(detail.stage == 1 && detail.cause.stage == 1 &&
        detail.cause.cause.code == vtr::audio_dynamics::error::invalid_state);
  CHECK(r.error().source == wav_app::origin::filter_process && r.error().stage == 1);
  CHECK(output.count == expected_float_header_size(header->info()));
}
TEST_CASE("contour-wav: meter observer preserves malformed corrupt and exhausted frame causes") {
  namespace am = vtr::audio_meter;
  std::array<am::channel_state, 2> state{};
  am::processor meter;
  REQUIRE(meter.bind(2, state));
  std::optional<am::fault> fault;
  wav_app::meter_observer observer{meter, fault};
  std::array<float, 2> input{.25f, .5f};
  CHECK(!observer(std::span(input).first(1)));
  REQUIRE(fault);
  CHECK(fault->code == am::error::malformed_frame);
  REQUIRE(observer(input));
  state[1].count = std::numeric_limits<std::uint64_t>::max();
  const auto before = state;
  CHECK(!observer(input));
  REQUIRE(fault);
  CHECK(fault->code == am::error::count_overflow && fault->channel == 1);
  CHECK(state == before);
  state[1].squares = -1;
  const auto r = observer(input);
  REQUIRE(!r);
  CHECK(r.error().source == wav_app::origin::observer);
  REQUIRE(fault);
  CHECK(fault->code == am::error::invalid_state);
}
