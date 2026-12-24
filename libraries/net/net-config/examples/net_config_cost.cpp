// What the address objects take: their bytes, and the messages of a day.
#include <cstdio>
#include <vtr/net_config/any_address.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace net = vtr::net;

int main() {
  std::printf("leased_address: %zu bytes\n", sizeof(net::leased_address));
  std::printf("any_address:    %zu bytes\n", sizeof(net::any_address));
  std::printf("any_address6:   %zu bytes\n", sizeof(net::any_address6));

  net::testing::office office;
  net::any_address address(office.machine, office.card, office.loop,
                           {.seed = vtr::random::key{1, 2}});
  vtr::io::cancel_source stop;
  office.loop.spawn(address.run(stop.token()));
  const auto sent = [&office] {
    return static_cast<unsigned long long>(office.card.stats().tx_frames);
  };
  office.run_for(vtr::time::seconds(60));
  std::printf("frames sent:    %llu in the first minute\n", sent());
  office.run_for(vtr::time::seconds(23 * 3600));
  std::printf("                %llu after 23 hours, with a lease of an hour\n", sent());
  stop.request_cancel();
  return office.run_to_the_end() ? 0 : 1;
}
