// What stands in the way of a machine's name on the local network, for whoever wraps a
// responder and wants to say why there is none (net::machine_name does, decision 0244).
#pragma once

#include <cstdint>

namespace vtr::mdns {

// Why a machine has no name, or could not say so.
enum class trouble : std::uint8_t {
  none,        // the machine has its name, and says so
  not_running, // run() has not begun, or it has ended
  no_address,  // the machine has no address yet that the name could stand for
  checking,    // the others are being asked whether one has the name (RFC 6762 8.1)
  taken,       // another machine has the name; another one is being tried (9)
  no_buffer,   // this machine has no memory for a message
  not_sent,    // the machine's network stack did not take the last message
};

// Words for it, for a display or a log.
[[nodiscard]] constexpr const char* describe(trouble why) noexcept {
  switch (why) {
  case trouble::none:
    return "nothing is wrong";
  case trouble::not_running:
    return "nobody is asking for a name";
  case trouble::no_address:
    return "this machine has no address yet";
  case trouble::checking:
    return "the name is still being checked";
  case trouble::taken:
    return "another machine has the name";
  case trouble::no_buffer:
    return "this machine has no buffer free";
  case trouble::not_sent:
    break;
  }
  return "this machine's network stack fails to send";
}

} // namespace vtr::mdns
