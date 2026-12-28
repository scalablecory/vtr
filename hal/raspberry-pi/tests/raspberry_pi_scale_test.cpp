// The scale's display of the usage guide (examples/scale_display.hpp) on a simulated Pi: by all
// that its top line showed over a while, that a weight which the scale did not send is never there,
// and that a scale which is well, and one which is not, is told of.
#include "../examples/parcel_bench.hpp"
#include "../examples/scale_display.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using vtr::time::milliseconds;

namespace {

using computer_type = decltype(parcel_bench::chip)::computer_type;

// The program on objects of its own, and a scale that sends what sends() says.
struct shop {
  parcel_bench on{};
  computer_type computer{on.chip};
  pi::text_screen<640, 360> screen{computer};
  pi::serial_port<computer_type> scale{computer, 9600};
  std::vector<std::string> tops{}; // each text of the top line, one after another

  void sends(int at_ms, std::string_view line) {
    on.after(milliseconds(at_ms), [this, line] { on.chip.serial_sends(line); });
  }
  void run(int seconds_long) {
    for (int half = 1; half < seconds_long * 2; ++half)
      on.after(milliseconds(half * 500 - 50), [this] {
        const std::string top = on.line(0);
        if (!top.empty() && (tops.empty() || tops.back() != top))
          tops.push_back(top);
      });
    on.after(seconds(seconds_long), [this] { on.stop.request_cancel(); });
    screen.start();
    scale.start();
    computer.run(weigh(computer, scale, screen.page(), on.stop.token()));
  }
  [[nodiscard]] bool showed(std::string_view text) const {
    return std::ranges::find(tops, text) != tops.end();
  }
};

} // namespace

TEST_CASE("pi scale: a cable that is out between two lines, twice, shows no rest of a weight") {
  shop at;
  for (const int second : {1, 2, 3, 5, 7, 8, 9})
    at.sends(second * 1000, "12.50 kg\r\n");
  at.sends(4000, "2.50 kg\r\n"); // it was out since a moment after 3 s, until after the 1
  at.sends(6000, ".50 kg\r\n");
  at.sends(10'000, "12.60 kg\r\n"); // one of the same length, that comes once
  at.run(11);
  CHECK(at.tops == std::vector<std::string>{"12.50 kg"});
  CHECK_EQ(at.scale.stats().lines, 10u); // the port knows of nothing
}

TEST_CASE("pi scale: a cable that is plugged in later shows no rest of a weight") {
  shop at;
  at.sends(2000, "2.50 kg\r\n");
  at.sends(3000, "12.50 kg\r\n");
  at.sends(3900, "12.50 kg\r\n");
  at.run(5);
  CHECK(at.tops == std::vector<std::string>{"12.50 kg"});
}

TEST_CASE("pi scale: control characters from the wire are drawn, and do nothing to the screen") {
  shop at;
  for (int second = 1; second < 6; ++second)
    at.sends(second * 1000, std::string_view("E\x1b[2J\0R\r\n", 9));
  at.run(6);
  CHECK(at.showed("No weight for 4 s. The scale says: E?[2J?R")); // "?" is what is no letter
}

TEST_CASE("pi scale: an empty scale that shows less than nothing is well") {
  shop at;
  for (int second = 1; second < 9; ++second)
    at.sends(second * 1000, second < 5 ? "-0.05 kg\r\n" : "+0.10 kg\r\n");
  at.run(9);
  CHECK((at.tops == std::vector<std::string>{"-0.05 kg", "+0.10 kg"}));
}

TEST_CASE("pi scale: with no weight for some seconds, the line that the scale sends instead is "
          "shown") {
  shop at;
  for (int second = 1; second < 8; ++second)
    at.sends(second * 1000, "ST,GS,  12.50 kg,N=0001,T=0.00,0000\r\n");
  at.run(8);
  CHECK(at.showed("No weight for 6 s. The scale says: ST,GS,  12.50 kg,N=0001,T=0.00,0000"));
  shop off;
  off.sends(1000, "12.50 kg\r\n");
  off.sends(2000, "12.50 kg\r\n");
  off.run(9);
  CHECK(off.showed("12.50 kg"));
  CHECK(off.showed("No weight for 5 s")); // and no old one beside it
}
