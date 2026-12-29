// The test of clinic.hpp: its private name server on a good day and on a bad one, on a network that
// the test makes up. Nothing leaves the program.
#include "clinic.hpp"

#include <vtr/dns/testing/private_server.hpp>
#include <vtr/net/testing/expect_failure.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/testing/server.hpp>

int main() {
  const auto ask = [](auto& plain) {
    return show_hours_in_private(plain, {.address = "192.0.2.53", .name = "dns.example"});
  };
  // guide: test
  net::testing::made_up_network net;
  web::testing::server clinic(net, "https://clinic.example");
  clinic.answer("/hours", "Monday to Friday, 8:00 to 17:00\n");
  dns::testing::private_server names(net, "192.0.2.53", "dns.example");
  net.names_silent(); // whatever is asked in the clear is not answered
  net::run(net, ask);

  names.certificate_until(-1); // its last day was yesterday
  net::testing::expect_failure(net, ask, dns::privacy_error::expired);
  // guide: end
}
