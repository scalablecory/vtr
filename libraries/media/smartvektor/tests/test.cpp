#include <array>
#include <cmath>
#include <limits>
#include <vtr/smartvektor/model.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::smartvektor;
TEST_CASE("smartvektor: rate and control domain produces strictly stable sections") {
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
TEST_CASE("smartvektor: repeated default preparation and silence are deterministic") {
  auto co = prepare(48000);
  REQUIRE(co);
  CHECK(*co == *prepare(48000));
  std::array<vtr::signal_filter::section_state, 8> state{};
  std::array<double, 2> work{};
  vtr::audio_process::cascade filter;
  REQUIRE(filter.bind(*co, 2, state, work));
  std::array<float, 64> silence{}, out{};
  REQUIRE(filter.process(silence, out).produced == 32);
  CHECK(out == silence);
}
