// What a made_up_network consists of, for this component's sources.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/net/testing/datagram_server.hpp>
#include <vtr/net/testing/detail/links_state.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/made_up_ports.hpp>
#include <vtr/net/testing/test_authority.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace vtr::net::testing::detail {

// A machine that the test made. It has an address of each family, or the one that is its name.
struct host {
  std::string name;
  io::ipv6_address six{}, four{}; // the unspecified address: none of that family
  bool silent = false;
};

// A port that somebody listens on. It belongs to the backend and stays there once closed.
struct door {
  network_state* net;
  io::ipv6_endpoint at;
  const host* of;                       // null: this machine's
  std::deque<made_up_stream> arrived{}; // connections that nobody has accepted yet
  std::deque<io::op_id> waiting{};      // accepts
};

// A UDP port of another machine, its server's.
struct datagram_door {
  const host* of = nullptr;
  std::uint16_t port = 0;
  std::function<void(const heard_datagram&)> hears;
};

// Who can say what a server waits for.
class teller {
public:
  // Adds a line for each of its connections, or one when it has none, each with "; " before it.
  virtual void tell(std::string& out) const = 0;

protected:
  teller() = default;
  ~teller() = default;
};

// Where an address is.
enum class side : std::uint8_t { here, there, nowhere };

struct network_state {
  explicit network_state(made_up_config config);

  // --- addresses (src/made_up_ports.cpp) ----------------------------------------------------
  [[nodiscard]] side side_of(const io::ipv6_address& at) const noexcept;
  [[nodiscard]] const host* host_at(const io::ipv6_address& at) const noexcept;
  [[nodiscard]] const host* find(std::string_view name) const noexcept;
  // The machine with this name, made if there is none. Throws: invalid_argument.
  host& add(std::string_view name);
  // This machine's address towards `other`.
  [[nodiscard]] static io::ipv6_address own_towards(const io::ipv6_address& other) noexcept;
  // The simulator's UDP sockets know IPv4 addresses alone: each IPv6 one gets a number there.
  io::ipv4_address udp_number(const io::ipv6_address& at);
  [[nodiscard]] io::ipv6_address from_udp_number(io::ipv4_address number,
                                                 const io::ipv6_address& receiver) const;
  // A port for datagrams that nobody gets.
  io::ipv4_endpoint udp_nowhere(std::uint16_t port);

  // --- UDP to other machines (src/datagram_server.cpp) --------------------------------------
  // The server that a datagram to `to` reaches now; null when it is lost.
  [[nodiscard]] const datagram_door* datagram_door_at(const io::ipv6_endpoint& to) const noexcept;
  // From this machine to another, and from another's to this one after `late`.
  void datagram_leaves(const io::ipv6_endpoint& from, const io::ipv6_endpoint& to,
                       std::span<const std::byte> bytes);
  void datagram_comes(const io::ipv6_endpoint& from, const io::ipv6_endpoint& to,
                      std::vector<std::byte> bytes, time::duration late);

  // --- connections --------------------------------------------------------------------------
  // Throws: state_conflict (address_in_use).
  made_up_listener open(io::ipv6_endpoint at, const host* of);
  [[nodiscard]] door* door_at(const io::ipv6_endpoint& to) noexcept;
  std::uint16_t free_port() noexcept;
  task<io::outcome<made_up_stream>> connect(io::ipv6_endpoint to, io::cancel_token stop);
  // Gives the first connection at a door to the first accept, if there are both.
  void hand_over(door& at);

  void unplug() noexcept {
    cable_in = false;
    cable.unplug();
  }
  void plug_in() {
    cable_in = true;
    cable.plug_in();
  }

  // --- names --------------------------------------------------------------------------------
  task<dns::result> look_up(std::string name, std::uint16_t type, io::cancel_token stop);

  // --- time ---------------------------------------------------------------------------------
  bool poll() noexcept;
  void wait(time::instant deadline) noexcept;
  void settle();
  // Runs until `done()`, for the servers: what they wait for is over when they are told to stop.
  void drive_until(const std::function<bool()>& done);
  void stalled() const;
  [[nodiscard]] std::string seed_note() const;
  [[nodiscard]] std::int64_t unix_seconds() const noexcept;

  // Made when a certificate is first asked for.
  test_authority& authority();

  made_up_config how;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor program_loop{clock};
  exec::executor server_loop{clock}; // of its own, so that net::run waits for the program alone
  sim::io_backend devices{world};
  sim::cable cable{world}; // for the open streams: it is in one event after plug_in()
  bool cable_in = true;    // for who connects or asks for a name
  sim::datagram_network datagrams{devices, {.refuse_unbound = true}};
  std::vector<sim::datagram_socket> udp_sinks; // udp_nowhere's
  std::map<io::ipv6_address, io::ipv4_address> udp_numbers;
  std::vector<datagram_door*> datagram_doors; // the servers' own
  // For each address and port of a server that said something: who says it here.
  std::map<io::ipv4_endpoint, sim::datagram_socket> other_sockets;

  std::deque<host> hosts;       // they stay where they are
  std::vector<door*> doors;     // the open ones
  std::vector<teller*> tellers; // the servers
  links_state links{*this};     // for names under .local
  bool names_silent = false;
  std::uint16_t next_port = 49152;
  std::int64_t date; // when the world's time was 0, in seconds since 1970
  std::optional<test_authority> signs;
  made_up_chance chance;
  made_up_time wall{*this};
  time::instant last_turn{}; // poll()'s: when the time last moved
  std::uint32_t turns = 0;   // and how often it was called since

  // A call of ctrl_c that waits, in its frame.
  struct key_waiter {
    io::linked_cancel_source wake;
    bool pressed = false;
  };
  std::vector<key_waiter*> at_the_key;
  std::vector<std::string> told;
  std::map<std::string, made_up_file, std::less<>> files;
  bool disk_without_rights = false;
  crypto::cpu_features processor{}; // what the test says that it has
};

} // namespace vtr::net::testing::detail
