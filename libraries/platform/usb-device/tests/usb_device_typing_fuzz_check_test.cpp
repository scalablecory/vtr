// The check of the fuzz target for typing, checked: it follows an input, and it finds a line that
// is not heard.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

#include "../fuzz/usb_device_typing_check.hpp"

using usb_device_typing_check::check;

namespace {

std::span<const std::uint8_t> bytes(const std::string& text) {
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}
// A port that is opened and read until its question has no answer any more.
std::string opened() {
  std::string steps(1, '\0');
  for (unsigned n = 0; n < 5; ++n)
    steps += "\x03\x3f";
  return steps;
}
std::string packet(std::string_view what) {
  return std::string("\x02") + static_cast<char>(what.size()) + std::string(what);
}

} // namespace

TEST_CASE("usb-device typing fuzz check: an input without a step ends with a line") {
  const auto got = check({});
  CHECK_EQ(got.wrong, "");
  CHECK_EQ(got.lines, 1u);
}

TEST_CASE("usb-device typing fuzz check: lines and keys of an input reach the program") {
  const auto got = check(bytes(opened() + packet("one\rtwo\r") + "\x03\x05" + "\x08\x01" +
                               packet("abc") + "\x03\x05"));
  CHECK_EQ(got.wrong, "");
  CHECK_EQ(got.lines, 3u);
  CHECK_EQ(got.keys, 3u);
}

TEST_CASE("usb-device typing fuzz check: a last line that is lost is missed") {
  CHECK(check({}, true).wrong.contains("not heard"));
}
