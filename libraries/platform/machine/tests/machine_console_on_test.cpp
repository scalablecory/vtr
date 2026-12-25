// A console on a port that takes nothing for a while: what the far end reads, and that it is told
// how much it missed.
#include <cstdint>
#include <string>
#include <vtr/machine/console_on.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
struct wire {
  std::string read;
  std::uint64_t now = 0;
  std::uint64_t room = ~0ull; // how many characters it still takes
};
struct port {
  wire* to;
  bool room() noexcept { return to->room != 0; }
  void send(std::uint8_t byte) noexcept {
    --to->room;
    to->read.push_back(static_cast<char>(byte));
  }
  std::uint64_t ticks() noexcept { return to->now; }
  std::uint64_t stall_ticks() noexcept { return 6400; }
  void pause() noexcept { to->now += 100; }
};
static_assert(machine::console<machine::console_on<port>>);
} // namespace

TEST_CASE("console: a text goes out as it is, with a carriage return before a newline") {
  wire far;
  machine::console_on out(port{&far});
  out.write("one\n");
  out.write("");
  out.write("two");
  CHECK_EQ(far.read, "one\r\ntwo");
}

TEST_CASE("console: a reader who comes back is told how many characters it missed") {
  wire far;
  machine::console_on out(port{&far});
  far.room = 2;
  out.write("abcd"); // two of them
  out.write("0123456789\n");
  CHECK_EQ(far.read, "ab");
  const std::uint64_t waited = far.now;
  out.write("nobody"); // one look, no wait
  CHECK_EQ(far.now, waited);
  far.room = ~0ull;
  out.write("back\n");
  CHECK_EQ(far.read, "ab[19 characters lost]\r\nback\r\n");
  out.write("again\n"); // told once
  CHECK_EQ(far.read, "ab[19 characters lost]\r\nback\r\nagain\r\n");
}

TEST_CASE("console: a port that stalls on the message itself is told all of it later") {
  wire far;
  machine::console_on out(port{&far});
  far.room = 0;
  out.write("0123456789");
  far.room = 3;
  out.write("");
  CHECK_EQ(far.read, "[10");
  far.room = ~0ull;
  far.read.clear();
  out.write("on\n");
  CHECK_EQ(far.read, "[10 characters lost]\r\non\r\n");
}

TEST_CASE("console: last words wait for a stalled port once more") {
  wire far;
  machine::console_on out(port{&far});
  far.room = 0;
  out.write("lost");
  const std::uint64_t waited = far.now;
  out.last_words("panic");
  CHECK_EQ(far.now, 2 * waited);
}
