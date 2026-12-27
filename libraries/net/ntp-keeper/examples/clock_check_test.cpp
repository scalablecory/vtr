// The test of clock_check.hpp: a server that is right, one that lies, one that is silent, and a
// name that does not exist, on a network that the test makes up. Nothing leaves the program, and
// the ten seconds of patience pass at once.
#include "clock_check.hpp"

#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/ntp/testing/time_server.hpp>

using namespace vtr;
using namespace vtr::literals;

int main() {
  const auto check = [](const char* server) {
    return [server](auto& net) { return check_clock(net, server); };
  };
  net::testing::made_up_network net;
  const ntp::testing::time_server good(net, "time.example");
  net::run(net, check("time.example"));

  // One server is believed, so one that lies makes this computer look wrong.
  const ntp::testing::time_server liar(net, "liar.example", {.clock = timebase::ahead(24_h)});
  net::run(net, check("liar.example"));

  ntp::testing::time_server busy(net, "busy.example");
  busy.how.edit = [](ntp::packet& says) {
    says.stratum = 0;
    says.reference_id = ntp::rate_code;
  };
  net::testing::expect_failure(net, check("busy.example"), ntp::ask_error::asked_too_often);

  net.add_host("silent.example");
  net.silence("silent.example");
  net::testing::expect_failure(net, check("silent.example"), ntp::ask_error::nobody_answers);
  net::testing::expect_failure(net, check("nowhere.example"), ntp::ask_error::no_such_name);
}
