// One program on five days of an office, and what it has after two minutes. Each day runs
// with five seeds.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace net = vtr::net;

// guide: days
using net::testing::manner;
using net::testing::office;

struct day {
  const char* what;
  void (*begins)(office&);
};
const day days[] = {
    {"a good day", [](office&) {}},
    {"the cable loses a frame in ten", [](office& o) { o.network.seg.config().loss = 0.1; }},
    {"somebody has 10.0.0.50 already", [](office& o) { o.network.add_host(50); }},
    {"the server refuses everybody", [](office& o) { o.dhcp.now = manner::refuses; }},
    {"it offers, and says no more", [](office& o) { o.dhcp.now = manner::stops_short; }},
};

std::string evening_of(const day& today, unsigned seed) {
  office office(seed);
  today.begins(office);
  net::leased_address address(office.machine, office.loop, {.seed = vtr::random::key{seed, 2}});
  vtr::io::cancel_source stop;
  office.loop.spawn(address.run(stop.token()));
  office.run_for(vtr::time::seconds(120));

  const net::address_state now = address.now();
  stop.request_cancel();
  if (!office.run_to_the_end())
    std::abort();
  return now.address.is_any() ? describe(now.trouble) : vtr::io::text(now.address).c_str();
}

int main() {
  for (const day& today : days) {
    const std::string first = evening_of(today, 1);
    std::printf("%s: %s\n", today.what, first.c_str());
    for (unsigned seed = 2; seed <= 5; ++seed)
      if (const std::string other = evening_of(today, seed); other != first)
        std::printf("  but with seed %u: %s\n", seed, other.c_str());
  }
}
// guide: end
