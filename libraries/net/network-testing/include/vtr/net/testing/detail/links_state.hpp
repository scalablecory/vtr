// The links of a made_up_network, and who is on them, for this component's sources.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <vector>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/testing/made_up_links.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing::detail {

struct group_datagram {
  io::ipv6_endpoint from, to;
  std::vector<std::byte> bytes;
};

// Another machine on a link. It has IPv4 alone.
struct station {
  made_up_link on;
  io::ipv4_address address;
  std::function<void(const group_datagram&)> hears; // once for each datagram that reaches it
};

// It belongs to the backend and stays there once closed.
struct group_port {
  network_state* net;
  made_up_link on;
  const station* of; // null: this machine's
  std::uint16_t port;
  std::deque<group_datagram> arrived{}; // that nobody has read yet
  std::deque<io::op_id> readers{};
};

struct links_state {
  explicit links_state(network_state& of) noexcept;

  // This machine's place on one link.
  struct place {
    bool joined = false;
    link_info info;
  };
  [[nodiscard]] place& at(made_up_link which) noexcept {
    return places[static_cast<std::size_t>(which)];
  }
  // The link with this number, if the machine is on it.
  [[nodiscard]] const place* of_number(unsigned number) const noexcept;
  void join(made_up_link which);
  void leave(made_up_link which) noexcept;
  // Something that links() says is another now.
  void tell_change() noexcept;

  // Throws: state_conflict (address_in_use) for port 5353 of this machine while somebody keeps it.
  // Port 0: a free one.
  made_up_group_socket open(made_up_link on, const station* of, std::uint16_t port);
  void send(const group_port& from, const io::ipv6_endpoint& to, std::span<const std::byte> bytes);
  // A machine that the test makes there gets its next address. It stays until it is taken off.
  [[nodiscard]] io::ipv4_address next_address(made_up_link on) noexcept;

  network_state* net;
  std::array<place, 2> places{};
  std::array<std::uint8_t, 2> given{}; // the last address of each link that a neighbor has
  sync::event changed;                 // pulsed
  std::uint64_t changes = 1;           // how many there have been
  time::duration asleep{};             // how long this machine has slept in all
  own_name called{};                   // this machine's
  bool bridged = false;                // both links are one network
  bool port_kept = false;              // another program has port 5353 of this machine for itself
  std::uint16_t next_port = 40000;     // of who asks once
  std::vector<group_port*> ports;      // the open ones, in the order they came
  std::vector<const station*> stations;

private:
  void arrive(made_up_link on, const station* at, const group_datagram& what);
  [[nodiscard]] bool hears(const group_port& at, made_up_link sent_on) const noexcept;
};

} // namespace vtr::net::testing::detail
