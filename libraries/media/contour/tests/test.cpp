#include <array>
#include <cmath>
#include <limits>
#include <vtr/contour/model.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::contour;

TEST_CASE("contour: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::invalid_rate, error::unrepresentable), "");
}

TEST_CASE("contour: rate and control domain produces strictly stable sections") {
  for (double rate : {10000., 11111.25, 44100., 48000., 96000., 192000.})
    for (double bass : {0., .0990990990990991, .5, 1.})
      for (double treble : {0., .0990990990990991, .5, 1.}) {
        auto co = prepare(rate, {bass, treble});
        REQUIRE(co);
        for (auto c : *co)
          CHECK(vtr::signal_filter::validate(c));
      }
  CHECK(!prepare(9999));
  CHECK(!prepare(192001));
  CHECK(!prepare(48000, {-1, 0}));
  CHECK(!prepare(std::numeric_limits<double>::quiet_NaN()));
}
TEST_CASE("contour: repeated default preparation and silence are deterministic") {
  auto co = prepare(48000);
  REQUIRE(co);
  CHECK(*co == *prepare(48000));
  std::array<vtr::signal_filter::section_state, 8> state{};
  std::array<double, 2> work{};
  vtr::audio_process::cascade filter;
  REQUIRE(filter.bind(*co, 2, {state, work}));
  std::array<float, 64> silence{}, out{};
  REQUIRE(filter.process(silence, out).produced == 32);
  CHECK(out == silence);
}

TEST_CASE("contour: excited stereo channels match independent mono histories") {
  const auto co = prepare(48000);
  REQUIRE(co);
  std::array<vtr::signal_filter::section_state, 8> stereo_state{};
  std::array<vtr::signal_filter::section_state, 4> mono_state{};
  std::array<double, 2> stereo_work{};
  std::array<double, 1> mono_work{};
  vtr::audio_process::cascade stereo, mono;
  REQUIRE(stereo.bind(*co, 2, {stereo_state, stereo_work}));
  REQUIRE(mono.bind(*co, 1, {mono_state, mono_work}));
  for (unsigned i = 0; i < 512; ++i) {
    const float value =
        i == 0 ? 1.f : static_cast<float>(static_cast<int>((i * 73 + 19) % 257) - 128) / 256.f;
    std::array<float, 2> input{value, 0}, output{};
    std::array<float, 1> single{value}, expected{};
    REQUIRE(stereo.process(input, output).produced == 1);
    REQUIRE(mono.process(single, expected).produced == 1);
    CHECK(std::abs(output[0] - expected[0]) < 1e-7f && output[1] == 0);
  }
  for (std::size_t i = 4; i < stereo_state.size(); ++i)
    CHECK(stereo_state[i] == vtr::signal_filter::section_state{});
}
