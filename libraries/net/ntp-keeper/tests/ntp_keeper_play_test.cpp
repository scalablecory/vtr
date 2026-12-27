// The fuzz target's player: that an input reaches what it is meant to reach.
#include "../fuzz/play.hpp"

#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// Events for the player, as its header has them.
struct input {
  std::vector<std::byte> bytes{std::byte{0}}; // one exchange
  void event(unsigned kind, unsigned ms = 0) {
    bytes.push_back(static_cast<std::byte>(ms << 2 | kind));
  }
  void answer(const ntp::packet& says) {
    event(1, 20);
    std::array<std::byte, ntp::packet_size> packet;
    (void)ntp::encode(says, packet);
    bytes.insert(bytes.end(), packet.begin(), packet.end());
  }
};
ntp::packet honest() {
  ntp::packet p;
  p.mode = 4;
  p.stratum = 1;
  p.precision = -20;
  p.receive = p.transmit = {4'000'000'000, 5};
  return p;
}
std::string_view text(const char* wrong) { return wrong == nullptr ? "" : wrong; }

} // namespace

TEST_CASE("ntp-keeper play: an honest answer is reached, and is believed") {
  input in;
  in.answer(honest());
  const auto end = ntp::fuzzing::play(in.bytes);
  CHECK_EQ(text(end.wrong), "");
  CHECK(end.answered);
  CHECK_EQ(end.questions, 1u);
}

TEST_CASE("ntp-keeper play: silence, refusals and what cannot leave end in time") {
  CHECK_EQ(text(ntp::fuzzing::play({}).wrong), "");
  const auto silent = ntp::fuzzing::play(input{}.bytes);
  CHECK_EQ(text(silent.wrong), "");
  CHECK(!silent.answered);
  CHECK_EQ(silent.questions, 6u); // three for each address

  input refuses;
  ntp::packet kiss = honest();
  kiss.stratum = 0;
  refuses.answer(kiss);
  refuses.answer(kiss);
  CHECK_EQ(ntp::fuzzing::play(refuses.bytes).questions, 2u);

  input stuck;
  for (int i = 0; i < 40; ++i) {
    stuck.event(3);
    stuck.event(2);
  }
  const auto end = ntp::fuzzing::play(stuck.bytes);
  CHECK_EQ(text(end.wrong), "");
  CHECK(end.questions > 10u);
}
