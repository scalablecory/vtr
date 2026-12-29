// A private name server on a made_up_network, for the test of a program that looks its names up
// through dns::over_tls: a machine of its own that speaks TLS on port 853 with a certificate of
// the network's authority, and knows the names that the network has (add_host,
// web::testing::server).
//
//   made_up_network net;
//   dns::testing::private_server names(net, "192.0.2.53", "dns.example");
//   net.names_silent();                  // so nothing is found in the clear
//   names.certificate_until(-1);         // a bad day of its own
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns::testing {

// It ends before its network, and is made and ended while no program runs on that.
class private_server {
public:
  // At `address`, a text, with a certificate for `name`. Throws: as net::testing::server.
  private_server(net::testing::made_up_network& net, std::string_view address,
                 std::string_view name);
  ~private_server();
  private_server(const private_server&) = delete;
  private_server& operator=(const private_server&) = delete;

  // --- how it fails, from the next connection on ----------------------------------------------

  // The certificate is for another name; or its last day is so many days from now, and its first
  // one 90 days before that.
  void certificate_of(std::string_view name);
  void certificate_until(int days);
  // It made its certificate itself, and always shows that one. What it returns is the certificate
  // in DER, for `tls_server::exactly`.
  std::vector<std::byte> makes_its_own();

  // --- and from the next question on ----------------------------------------------------------

  // It takes connections and questions, and says nothing.
  void silent(bool now = true) noexcept;
  // It answers that it cannot say, whatever the name.
  void fails(bool now = true) noexcept;
  // It speaks no DNS over its secure connection.
  void talks_nonsense() noexcept;
  void answers_after(time::duration wait) noexcept;

  // --- what it saw ------------------------------------------------------------------------------

  // The names that it was asked for: a program asks for each kind of address by itself.
  [[nodiscard]] const std::vector<std::string>& asked() const noexcept;
  // How many connections there were, and how many there are.
  [[nodiscard]] std::size_t connections() const noexcept;
  [[nodiscard]] std::size_t open() const noexcept;

private:
  struct state;
  state* state_; // its own
};

} // namespace vtr::dns::testing
