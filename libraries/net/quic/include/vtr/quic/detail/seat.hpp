// A connection's place in the endpoint that has it: what the endpoint keeps of each one, inside
// the connection, so that no step of the endpoint looks at the others. The connection says when
// one of its IDs begins or ends and when its state changes; whoever drives a connection by hand
// (a test, a driver of its own) need not tell the endpoint anything.
//
// A client's connection has no endpoint: its seat stays empty and it calls nothing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/intrusive.hpp>
#include <vtr/time/timer_heap.hpp>

namespace vtr::quic {
class connection;
} // namespace vtr::quic

namespace vtr::quic::detail {

struct seat;

// What finds a connection.
enum class name_kind : std::uint8_t {
  id,         // one that it drew itself
  first_id,   // its client's choice, for the first packets, which nobody had when it came
  reset_token // the stateless reset token of an ID of the client's that it has used
};

// The endpoint, as its connections see it. All are called from inside the connection's own
// functions, so none may change the connection.
class seat_owner {
public:
  // Honest clients draw their tokens from 16 random bytes: no two are equal.
  static constexpr unsigned max_same_token = 8;
  enum class answer : std::uint8_t { added, taken, no_memory };
  // `name` finds the connection from now on. `taken` when an `id` already is another's: the
  // connection draws a new one; or when max_same_token connections have the same
  // `reset_token`: a reset does not find this one, and its idle timeout ends it.
  virtual answer add_name(seat& of, name_kind kind, std::span<const std::byte> name) noexcept = 0;
  // Of one that was added, before the connection forgets it.
  virtual void remove_name(seat& of, name_kind kind, std::span<const std::byte> name) noexcept = 0;
  // The connection's state is another one.
  virtual void state_changed(seat& of) noexcept = 0;
  // The connection has something to send that nobody asked it for.
  virtual void wants_turn(seat& of) noexcept = 0;
  // The connection ends or is made anew: it leaves every list, its names being removed.
  virtual void leave(seat& of) noexcept = 0;

protected:
  ~seat_owner() = default;
};

// The lists that a connection can be in: one by its state always, and those whose turn it is.
struct place_hook : list_hook {};
struct ready_hook : list_hook {};

// Written by the endpoint. The timer is the connection's next one, for the driver.
struct seat : time::timer_node, place_hook, ready_hook {
  enum class place : std::uint8_t { none, free, unvalidated, open, closing };

  explicit seat(connection& c) noexcept : of(&c) {}

  connection* of;
  seat_owner* owner = nullptr;
  std::uint32_t number = 0; // the connection's index in the endpoint's slots
  place in = place::none;   // the list that place_hook links it in
  bool session = false;     // the factory made it a TLS session and was not told of its end
  bool live = false;        // its handshake goes on, or it is established (endpoint::live)
  // The driver's: 1 and the number of the turn whose datagrams are on their way to the socket, 0
  // without one (detail/together.hpp).
  std::uint8_t sending = 0;
  // The driver's: its next turn came while those datagrams were on their way, so it is ready again
  // with the answer to the last of them.
  bool again = false;
};

} // namespace vtr::quic::detail
