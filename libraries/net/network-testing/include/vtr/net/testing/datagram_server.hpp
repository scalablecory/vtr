// A server on another machine of a made_up_network that speaks UDP: a function is called with
// each datagram that arrives there, and answers or does not:
//
//   net::testing::datagram_server echo(net, "echo.example", 7, [](auto& self, const auto& got) {
//     self.says(got, got.bytes);         // back to whoever sent it
//     self.says(got, got.bytes, 2_s);    // and again, two seconds late
//   });
//
// The way there takes `made_up_config::one_way`, and as long back. What is sent while the cable
// is out, or to a machine that is silent, is lost; so is what arrives then.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// A datagram as its receiver sees it. The bytes are good during the call.
struct heard_datagram {
  std::span<const std::byte> bytes;
  io::ipv6_endpoint from;
  io::ipv6_endpoint to; // the address of the server's machine that it was sent to
};

// The server. It ends before its network.
class datagram_server {
public:
  using answer = std::function<void(datagram_server&, const heard_datagram&)>;

  // On the machine `host`, which is made if there is none. Throws: invalid_argument for what is
  // no name; state_conflict (address_in_use) when a datagram_server has that port.
  datagram_server(made_up_network& net, std::string_view host, std::uint16_t port, answer hears);
  ~datagram_server();
  datagram_server(const datagram_server&) = delete;
  datagram_server& operator=(const datagram_server&) = delete;

  // Sends `bytes` to whoever sent `to`, from the address and the port that it was sent to. They
  // are copied, and leave after `late`.
  void says(const heard_datagram& to, std::span<const std::byte> bytes,
            time::duration late = time::duration::zero());

private:
  struct state;
  state* state_; // its own
};

} // namespace vtr::net::testing
