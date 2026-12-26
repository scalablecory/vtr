// A server on a made_up_network that does what a list says, for a program that has to cope
// with a server that does it wrong:
//
//   using net::testing::step;
//   net::testing::server lab(net, "lab.example", 7000,
//                            {step::hears("\n"), step::says("21."), step::unplugs()});
//
// Every connection is played the list from its start, whatever the others are at. After the
// last step the connection stays open and silent, and what the program says is taken and kept,
// until the program closes it.
//
//   answers too early     no `hears` before the first `says`
//   says too much         a `says` after the answer
//   stops in the middle   the list ends there
//   never takes it        waits(1_h) first: nothing is read meanwhile, and once 64 KiB lie there
//                         the program's writes wait, too
//   a byte a second       drips("21.5\n")
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// One thing that a server does.
class step {
public:
  // Sends these bytes at once.
  static step says(std::string bytes) { return {kind::say, std::move(bytes), {}}; }
  // Waits until `text` has come, after what an earlier `hears` waited for.
  static step hears(std::string text) { return {kind::hear, std::move(text), {}}; }
  static step waits(time::duration time) { return {kind::wait, {}, time}; }
  // Sends these bytes one by one, and waits that long after each.
  static step drips(std::string bytes, time::duration after_each = time::seconds(1)) {
    return {kind::drip, std::move(bytes), after_each};
  }
  // Closes the connection as one that has said everything, or as a program that crashed.
  static step hangs_up() { return {kind::hang_up, {}, {}}; }
  static step resets() { return {kind::reset, {}, {}}; }
  // Pulls the cable of the program's machine out, and puts it in again.
  static step unplugs() { return {kind::unplug, {}, {}}; }
  static step plugs_in() { return {kind::plug_in, {}, {}}; }

  // For the servers.
  enum class kind : std::uint8_t { say, hear, wait, drip, hang_up, reset, unplug, plug_in };
  step(kind does, std::string bytes, time::duration time)
      : what(does), text(std::move(bytes)), lasts(time) {}
  kind what;
  std::string text;
  time::duration lasts;
};

// The server. It ends before its network, and is made and ended while no program runs on that.
class server {
public:
  // On the machine `host`, which is made if there is none. Throws: invalid_argument for what is
  // no name; state_conflict (address_in_use) when a server has that port.
  server(made_up_network& net, std::string_view host, std::uint16_t port,
         std::initializer_list<step> steps);
  ~server();
  server(const server&) = delete;
  server& operator=(const server&) = delete;

  // What it does from the next connection on.
  void plays(std::initializer_list<step> steps);

  // How many connections there have been.
  [[nodiscard]] std::size_t connections();
  // What the last one brought; or the one of this number, from 0. Empty for none.
  [[nodiscard]] std::string heard();
  [[nodiscard]] std::string heard(std::size_t connection);

private:
  struct state;
  state* state_; // its own
};

} // namespace vtr::net::testing
