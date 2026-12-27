// Another machine on one of a made_up_network's links, with a name of its own under .local: who
// types the name of the program's machine, and whom the program finds.
//
//   net::testing::made_up_network net;
//   net::testing::made_up_neighbor phone(net, net::testing::made_up_link::cable, "phone");
//   ...
//   CHECK(co_await phone.finds("coffee.local") == net.address_on(made_up_link::cable));
//
// It has IPv4 alone, and answers for its name as every machine with multicast DNS does. It ends
// before its network, and is made and ended while no program runs on that.
#pragma once

#include <cstdint>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net/testing/made_up_links.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// The machine, from when it is made until it is destroyed; then it says goodbye.
class made_up_neighbor {
public:
  // It has its name when this returns. Throws: invalid_argument for what is no host name.
  made_up_neighbor(made_up_network& net, made_up_link where, const char* name);
  ~made_up_neighbor();
  made_up_neighbor(const made_up_neighbor&) = delete;
  made_up_neighbor& operator=(const made_up_neighbor&) = delete;

  [[nodiscard]] io::ipv4_address address() const noexcept;
  // Its name now, without ".local": "coffee-2" when the program's machine had "coffee".
  [[nodiscard]] const char* name() const noexcept;

  // Asks the others for the name, as somebody does who types it: "coffee.local". The unspecified
  // address when nobody answers within three seconds. For the program's loop.
  task<io::ipv4_address> finds(const char* wanted);
  // Tells everybody on its link that the name has this address, for so long, true or not: a
  // goodbye with zero. For the program's loop.
  task<void> says(const char* name, io::ipv4_address there, std::uint32_t seconds);
  // Asks nobody: what it still knows from what was said, each record for its lifetime, and for
  // one second after a goodbye (RFC 6762 10.1).
  [[nodiscard]] io::ipv4_address knows(const char* wanted) const;
  // How often it was told the name with this address since `from`, goodbyes not counted.
  [[nodiscard]] unsigned times_told(const char* wanted, io::ipv4_address there,
                                    time::instant from) const;
  // How many probes for the name it heard since `from`.
  [[nodiscard]] unsigned probes_heard(const char* wanted, time::instant from) const;

private:
  struct state;
  state* state_; // its own
};

} // namespace vtr::net::testing
