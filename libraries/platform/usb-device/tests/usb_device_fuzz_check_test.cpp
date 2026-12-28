// The fuzz target's check, checked: it follows an input, and it finds a packet that a reader lost.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

#include "../fuzz/usb_device_check.hpp"

using usb_device_check::check;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

TEST_CASE("usb-device fuzz check: an input without a step ends with a good host") {
  const auto got = check({});
  CHECK_EQ(got.wrong, "");
  CHECK_EQ(got.lines, 1u);
  CHECK(got.counted);
}

TEST_CASE("usb-device fuzz check: a day of a device is followed and added up") {
  const auto got = check(bytes("t3mdWlt5lDt9dWlPt2pml"));
  CHECK_EQ(got.wrong, "");
  CHECK_EQ(got.lines, 20u);
  CHECK(got.counted);
}

TEST_CASE("usb-device fuzz check: a packet that the reader loses is missed") {
  const auto got = check(bytes("t3mdWlt5l"), true);
  CHECK(got.wrong.contains("said"));
}

TEST_CASE("usb-device fuzz check: a lost ACK while a port is closed and opened loses no line") {
  // The text's packet, or one near it, has the mishap; then DTR falls and rises.
  for (const char how : {'0', '1', '2'})
    for (const char when : {'0', '1', '2', '3'}) {
      const std::string life = std::string("mdWlt3w1x") + how + when + "i2Dt5dWlt2l";
      const auto got = check(bytes(life));
      CHECK_EQ(got.wrong, "");
      CHECK(got.counted);
    }
}

TEST_CASE("usb-device fuzz check: toggles are not judged after a request that may reset them") {
  const auto got = check(bytes("mt3dWlc0009010000000000ll"));
  CHECK_EQ(got.wrong, "");
  CHECK(!got.counted);
}

} // namespace
