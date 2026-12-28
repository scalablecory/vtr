// The test of trains.hpp: its server on a good day and on bad ones, on a network that the test
// makes up. Nothing leaves the program, and the ten seconds pass at once.
#include "trains.hpp"

#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/testing/server.hpp>

int main() {
  const auto ask = [](auto& net) { return show_trains(net, "Utrecht"); };
  net::testing::made_up_network net;
  web::testing::server trains(net, "https://trains.example");
  trains.answer("/next?from=Utrecht", R"([{"number": 2865, "to": "Leiden", "minutes": 4}])");
  trains.answer("/trains/2865", R"({"platform": "11b"})");
  net::run(net, ask);

  trains.certificate_expired();
  net::testing::expect_failure(net, ask, web::error::certificate_expired);

  trains.works_again();
  trains.hang_after(10); // bytes of its answer
  net::testing::expect_failure(net, ask, web::error::timed_out);
}
