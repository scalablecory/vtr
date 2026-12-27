// The names contract (names_contract.hpp) on the made-up network: machine_name as on a system.
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/neighbors/testing/names_contract.hpp>

#include <cstdint>
#include <cstdio>
#include <utility>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::testing::made_up_link;

namespace {

struct on_a_system {
  static constexpr bool shares_port = true;

  net::testing::made_up_network net;
  net::testing::made_up_neighbor other{net, made_up_link::cable, "printer"};

  auto& network() noexcept { return net; }
  bool run(task<void> work) {
    net::run(net, [&](auto&) { return std::move(work); });
    return true;
  }
  [[nodiscard]] io::ipv4_address own_address() const { return net.address_on(made_up_link::cable); }
  [[nodiscard]] io::ipv4_address printer() const { return other.address(); }
  task<io::ipv4_address> others_find(const char* name) { return other.finds(name); }
  task<void> others_say(const char* name, io::ipv4_address there, std::uint32_t seconds) {
    return other.says(name, there, seconds);
  }
  [[nodiscard]] unsigned times_told(const char* name, io::ipv4_address there,
                                    time::instant from) const {
    return other.times_told(name, there, from);
  }
  [[nodiscard]] unsigned probes_heard(const char* name, time::instant from) const {
    return other.probes_heard(name, from);
  }
  void cable(bool in) { in ? net.join(made_up_link::cable) : net.leave(made_up_link::cable); }
};

} // namespace

TEST_CASE("names: machine_name on a network with links keeps the names contract") {
  for (const char* const name : net::testing::name_case_names) {
    on_a_system fixture;
    const auto report = net::testing::run_name_case(fixture, name);
    if (!report.ok())
      std::printf("%s: line %d: %s\n", name, report.line, report.expr);
    CHECK(report.ok());
  }
}
