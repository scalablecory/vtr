// The parcel counter of the usage guide (examples/parcel_counter.hpp) over some minutes of a day on
// a simulated Pi, by what its screen shows: also while the firmware says nothing, and while the
// power supply is weak. One case: the program's objects are static, as on a Pi.
#include "../examples/parcel_bench.hpp"
#include "../examples/parcel_counter.hpp"

#include <cstddef>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

using vtr::time::seconds;

namespace {

// The screen at one moment.
struct look {
  std::string heat;
  std::array<unsigned, 3> paper;
  std::vector<std::string> parcels;
};

} // namespace

TEST_CASE("pi parcels: a firmware that is silent and comes back loses no parcel and shows no old "
          "heat") {
  static parcel_bench on;
  static std::vector<look> looks;
  const auto look_at = [](int second) {
    on.after(seconds(second), [] {
      look now{on.line(0), on.paper(0), {}};
      for (std::size_t row = 1; row < 22 && !on.line(row).empty(); ++row)
        now.parcels.push_back(on.line(row));
      looks.push_back(now);
    });
  };
  on.chip.firmware.temperature_mc = 47'000;
  constexpr int first = 6, parcels = 18, each = 5; // one every 5 seconds
  for (int n = 0; n < parcels; ++n)
    on.after(seconds(first + n * each), [n] { on.scan(std::to_string(1'000'000 + n)); });
  look_at(9);
  on.after(seconds(10), [] {
    on.chip.mailbox.late = true;
    on.chip.firmware.temperature_mc = 60'000;
  });
  look_at(20);
  look_at(50);
  std::size_t before = 0, asked = 0; // the questions that the silent firmware got
  on.after(seconds(20), [&] { before = on.chip.mailbox.held.size(); });
  on.after(seconds(50), [&] { asked = on.chip.mailbox.held.size() - before; });
  on.after(seconds(51), [] { on.chip.mailbox.late = false; });
  look_at(62);
  on.after(seconds(63), [] { on.chip.firmware.throttle_now = 1; });
  look_at(70);
  on.after(seconds(71), [] { on.chip.firmware.throttle_now = 0; });
  look_at(80);
  on.after(seconds(100), [] { on.stop.request_cancel(); });
  look_at(99);

  static decltype(on.chip)::computer_type computer(on.chip);
  parcel_counter(computer, on.stop.token());

  REQUIRE(looks.size() == 7u);
  CHECK_EQ(looks[0].heat, "47 \xc2\xb0"
                          "C");
  CHECK(looks[0].paper[2] > looks[0].paper[0]); // blue
  for (const std::size_t silent : {1u, 2u})
    CHECK_EQ(looks[silent].heat, "The heat is not known.");
  CHECK(asked >= 4u);  // it is asked again,
  CHECK(asked <= 10u); // and no more than twice in 7 seconds
  CHECK_EQ(looks[3].heat, "60 \xc2\xb0"
                          "C");
  CHECK(looks[4].paper[0] > looks[4].paper[2]); // red
  CHECK(looks[5].paper[2] > looks[5].paper[0]);
  CHECK_EQ(looks[2].parcels.size(), 9u); // those of 6 to 46 seconds
  REQUIRE(looks[6].parcels.size() == static_cast<std::size_t>(parcels));
  for (int n = 0; n < parcels; ++n)
    CHECK_EQ(looks[6].parcels[static_cast<std::size_t>(n)],
             std::to_string(n + 1) + "  " + std::to_string(1'000'000 + n));
}
