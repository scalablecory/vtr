// What the address objects of this component answer: the machine's address, whose it is, why
// there is none, and the name servers that came with it (decision 0248 items 3 and 4).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/io/address.hpp>

namespace vtr::net {

// What stands in the way of an address from a server: of the last attempt that failed, until
// another one fails in another way. `none` while there is an address and nothing to complain of.
enum class address_trouble : std::uint8_t {
  none,
  not_running,      // run() has not begun, or it has ended
  pending,          // asked, and nothing is known yet
  silence,          // the last question got no answer
  strange_messages, // messages came, but none that is an answer to us
  unconfirmed,      // a server offers an address, and is silent when we ask for it
  refused,          // a server says no when we ask for what it offered
  none_left,        // a server answers without an address
  unusable,         // a server gives an address that no machine can have
  taken,            // another machine uses the address
  taken_back,       // the server takes back the address that we had
  lease_over,       // the address's time ran out before a server renewed it
  no_router,        // IPv6: no router tells where an address could come from
  no_room,          // IPv6: the machine's network stack has no place for one more address
  no_buffer,        // this machine has no memory for a message
  not_sent,         // the machine's network stack fails to send or to receive
};

// Words for it, for a display or a log.
[[nodiscard]] constexpr const char* describe(address_trouble why) noexcept {
  switch (why) {
  case address_trouble::none:
    return "nothing is wrong";
  case address_trouble::not_running:
    return "nobody is asking for an address";
  case address_trouble::pending:
    return "no answer yet";
  case address_trouble::silence:
    return "no server answers";
  case address_trouble::strange_messages:
    return "messages come, but none that we can use";
  case address_trouble::unconfirmed:
    return "a server offers an address, but does not confirm it";
  case address_trouble::refused:
    return "a server refuses the address that it offered";
  case address_trouble::none_left:
    return "a server answers, but has no address for us";
  case address_trouble::unusable:
    return "a server gives an address that no machine can use";
  case address_trouble::taken:
    return "another machine uses the address that we were given";
  case address_trouble::taken_back:
    return "the server has taken back the address that we had";
  case address_trouble::lease_over:
    return "the lease is over, and no server renewed it";
  case address_trouble::no_router:
    return "no router tells of an address";
  case address_trouble::no_room:
    return "this machine's network stack has no room for another address";
  case address_trouble::no_buffer:
    return "this machine has no buffer free";
  case address_trouble::not_sent:
    break;
  }
  return "this machine's network stack fails to send or to receive";
}

// Up to three name servers, the first to be asked first. A range: `for (auto s : servers)`.
template <class Address>
class name_server_list {
public:
  static constexpr std::size_t most = 3;
  // False, and nothing added, when it is there already or there is no room.
  constexpr bool add(const Address& server) noexcept {
    for (const Address& known : *this)
      if (known == server)
        return false;
    if (count_ == most)
      return false;
    servers_[count_++] = server;
    return true;
  }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return count_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] constexpr const Address* begin() const noexcept { return servers_.data(); }
  [[nodiscard]] constexpr const Address* end() const noexcept { return servers_.data() + count_; }
  [[nodiscard]] constexpr const Address& operator[](std::size_t i) const noexcept {
    return servers_[i];
  }
  constexpr bool operator==(const name_server_list&) const noexcept = default;

private:
  std::array<Address, most> servers_{}; // those from count_ on are zero
  std::uint8_t count_ = 0;
};

// An answer of now() and wait_for_change(). Two are equal when a program sees no difference.
template <class Address>
struct basic_address_state {
  using address_type = Address;
  Address address{};        // may be used; all zeros (`is_any()`) for none
  bool from_server = false; // or one that the machine made for itself
  address_trouble trouble = address_trouble::not_running;
  name_server_list<Address> name_servers{};
  constexpr bool operator==(const basic_address_state&) const noexcept = default;
};
using address_state = basic_address_state<io::ipv4_address>;
using address_state6 = basic_address_state<io::ipv6_address>;

} // namespace vtr::net
