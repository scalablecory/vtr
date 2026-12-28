// What becomes of the other lookups on a port when the task of the one that reads it is destroyed:
// on this system's own sockets, where the kernel may have taken a datagram for it already.
#include "lab.hpp"

#include <vtr/dns/testing/dropped_readers.hpp>

using namespace dns_linux_testing;
using dns::testing::dropped_readers;

TEST_CASE(
    "dns linux: when the task of a lookup that reads for others is destroyed as their answers "
    "come, all are found, and one of each port asks again at most") {
  lab t({}, "nameserver 127.0.0.3\n");
  auto server = uring::legacy::bind(
      t.ring, io::ipv4_endpoint{io::ipv4_address{0x7f000003}, dns::server_port});
  REQUIRE(server);
  for (int turns = 0; turns < 8; ++turns) {
    dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
    dropped_readers seen;
    exec::run(t.loop, dns::testing::drop_the_readers(t.loop, asked, *server, turns, seen), t.ring);
    std::printf("after %d turns: %zu found at once, %zu asked again\n", turns, seen.at_once,
                seen.asked_again);
    CHECK_EQ(seen.found, 12u);
    CHECK_EQ(seen.asked_again, 12 - seen.at_once);
    CHECK(seen.asked_again <= 6u);
  }
}
