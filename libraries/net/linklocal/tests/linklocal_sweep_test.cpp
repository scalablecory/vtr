// linklocal_stack_test: the agent on a native stack, stopped or told that its address is lost
// at every 100 ms of its life, on a quiet link and beside a host that has its first candidate.
#include <memory>
#include <string>

#include <vtr/linklocal/agent.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

struct agent_world {
  explicit agent_world(bool taken) {
    net.seg.config().latency = time::milliseconds(120); // longer than the sweeps' step
    if (taken)
      net.add_host(2, ip::interface_config{first, 16, {}});
  }
  net::testing::sim_network& network() { return net; }
  task<void> run(io::cancel_token stop) { return agent.run(stop); }
  std::string left() const {
    if (stack.interface().configured())
      return "the host has an address";
    return stack.probing().is_any() ? "" : "the stack probes";
  }
  std::string works() const {
    const io::ipv4_address held = stack.interface().address;
    if (agent.state().current() != linklocal::state::bound || !linklocal::is_link_local(held))
      return "it has no address";
    return net.hosts.size() == 2 && held == first ? "it has the other host's address" : "";
  }

  net::testing::sim_network net{21};
  net::stack& stack = net.add_host(1, false).net;
  io::ipv4_address first = linklocal::first_candidate(stack.mac());
  net::link_local_host_adapter host{stack};
  linklocal::agent<exec::executor, net::link_local_host_adapter> agent{
      net.ex, host, {.seed = random::key{5, 6}, .mac = stack.mac()}};
};

// Bound after at most 9 s, or 18 s past a taken candidate.
constexpr net::testing::sweep_plan plan{.length = time::seconds(20),
                                        .step = time::milliseconds(100),
                                        .bound = time::milliseconds(1),
                                        .settle = time::seconds(30)};

} // namespace

TEST_CASE("linklocal-stack: a stop at any moment leaves no address and no probe, and the agent "
          "runs again") {
  for (const bool taken : {false, true}) {
    const auto r =
        net::testing::sweep_stops([taken] { return std::make_unique<agent_world>(taken); }, plan);
    CHECK_EQ(r.failure, std::string());
  }
}

TEST_CASE("linklocal-stack: lost() at any moment leaves the agent with an address") {
  for (const bool taken : {false, true}) {
    const auto r =
        net::testing::sweep_events([taken] { return std::make_unique<agent_world>(taken); }, plan,
                                   [](agent_world& world) { world.agent.lost(); });
    CHECK_EQ(r.failure, std::string());
  }
}
