// Another machine on one of a made_up_network's links, with a name of its own under .local: who
// types the name of the program's machine, and whom the program finds.
//
//   net::testing::made_up_network net;
//   net::testing::made_up_neighbor phone(net, net::testing::made_up_link::cable, "phone");
//   ...
//   CHECK(co_await phone.finds("coffee.local") == net.address_on(made_up_link::cable));
//
// A printer is one that offers something:
//
//   net::testing::made_up_neighbor printer(net, made_up_link::cable, "hall-printer",
//                                          {.offers = {{"Kitchen printer", "_ipp._tcp", 631,
//                                                       {"ty=Model 5"}}}});
//
// It answers for its name and what it offers as every machine with multicast DNS does. That is
// all of it: a server that takes its connections is a net::testing::server or a
// web::testing::server whose host is its address. It ends before its network, and is made and
// ended while no program runs on that: one that comes later is unplugged at first, and one that
// goes earlier is switched off.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net/testing/made_up_links.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// Something that a machine offers.
struct made_up_service {
  std::string name; // "Kitchen printer"
  std::string type; // "_ipp._tcp"
  std::uint16_t port = 0;
  std::vector<std::string> text{}; // "ty=Model 5"
};

// Which addresses a machine has.
enum class made_up_addresses : std::uint8_t {
  ipv4,
  ipv6,       // a link-local one, and one of 2001:db8:0:1::/64 on the cable, :2:: on the wireless
  link_local, // that one alone
  both,       // IPv4 and the two of IPv6
};

// How a neighbor is.
struct made_up_neighbor_config {
  static constexpr std::size_t most_offers = 8;
  std::vector<made_up_service> offers{};
  made_up_addresses addresses = made_up_addresses::ipv4;

  // Whether there are not too many, each has a type, "_ipp._tcp", and no entry of a text is over
  // 255 bytes. Names and texts can still be too long for one message together.
  [[nodiscard]] bool valid() const noexcept;
};

// The machine, from when it is made until it is destroyed; then it says goodbye.
class made_up_neighbor {
public:
  // It has its name when this returns. Throws: invalid_argument for what is no host name, and
  // for a service that none can offer.
  made_up_neighbor(made_up_network& net, made_up_link where, const char* name,
                   made_up_neighbor_config how = {});
  ~made_up_neighbor();
  made_up_neighbor(const made_up_neighbor&) = delete;
  made_up_neighbor& operator=(const made_up_neighbor&) = delete;

  [[nodiscard]] io::ipv4_address address() const noexcept; // unspecified without one
  // Unspecified without one: the link-local one, and the other.
  [[nodiscard]] io::ipv6_address link_local() const noexcept;
  [[nodiscard]] io::ipv6_address address6() const noexcept;
  // Its name now, without ".local": "coffee-2" when the program's machine had "coffee".
  [[nodiscard]] const char* name() const noexcept;
  // The name of what it offers now: "Kitchen printer (2)" beside another "Kitchen printer".
  [[nodiscard]] const char* offer_name(std::size_t which) const noexcept;

  // Pulls its plug: it says nothing any more, not goodbye either. Plugged in again it announces
  // itself, as one that was just switched on.
  void unplug() noexcept;
  void plug_in() noexcept;
  // Its router gives it another address: it tells everybody. For one with IPv4.
  void give_address(io::ipv4_address address) noexcept;
  // From now on it says this about what it offers: "ty=Model 5", "status=no paper". It tells
  // everybody. Throws: invalid_argument for an entry over 255 bytes, for a text that no message
  // holds, or when it offers less.
  void describe_as(std::size_t which, const std::vector<std::string>& text);
  // Switches it off while a program runs: it says goodbye within the second, and stays silent.
  void switch_off() noexcept;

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
  // How often it was asked for what has this name and type since `from`: "_ipp._tcp.local".
  [[nodiscard]] unsigned questions_heard(const char* wanted, time::instant from) const;

private:
  struct state;
  state* state_; // its own
};

} // namespace vtr::net::testing
