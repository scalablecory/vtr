// The guide's test: the thermometer and its client (thermometer.hpp) over the test
// harness's in-memory link, which loses, duplicates and reorders datagrams from a fixed
// seed on a virtual clock, with the TLS double in place of TLS 1.3. Twenty seeds, each a
// different run of losses; every one must end with the answer and a clean close.
#include "thermometer.hpp"

#include <cstdio>
#include <vtr/quic/testing/harness.hpp>

namespace testing = vtr::quic::testing;
using thermometer_example::asker;
using thermometer_example::thermometer;

// guide: test
// One run: true when the client got the whole answer and closed with code 0, and the
// server saw that close. `lost` adds the packets each side declared lost and sent again.
bool asked_over_a_bad_link(std::uint64_t seed, std::uint64_t& lost) {
  testing::basic_harness<testing::storage> link(testing::harness_options{
      .seed = seed,
      .link = {.loss = 0.2, .duplicate = 0.05, .reorder = 0.1},
  });
  thermometer server_app;
  asker client_app;
  if (!link.start())
    return false;
  const bool ended = link.run_until([&] {
    server_app(link.server); // what a driver does after each datagram and timer
    client_app(link.client);
    return link.client.state() == vtr::quic::conn_state::closed &&
           link.server.state() == vtr::quic::conn_state::closed;
  });
  lost += link.client.statistics().lost_packets + link.server.statistics().lost_packets;
  const vtr::quic::close_info& seen = link.server.close_reason();
  return ended && client_app.answer == "21.5 C" && !seen.local && seen.app && seen.code == 0;
}
// guide: end

int main() {
  int answered = 0;
  std::uint64_t lost = 0;
  for (std::uint64_t seed = 1; seed <= 20; ++seed)
    answered += asked_over_a_bad_link(seed, lost) ? 1 : 0;
  std::printf("%d of 20 runs answered \"21.5 C\" and closed cleanly\n", answered);
  std::printf("packets lost and sent again: %s\n", lost > 0 ? "some" : "none");
  return answered == 20 ? 0 : 1;
}
