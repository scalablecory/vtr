// hello-web's Hyper-V twin, its own cases: hello.cpp served over a NetVSC adapter on the
// simulated VMBus host (hyperv_link.hpp), and what the host does to the adapter meanwhile. The
// other twin_*.cpp files are compiled into the same program, so every page, HTTPS, HTTP/2,
// HTTP/3, mDNS, SLAAC, DHCPv6, NTP and link-local case runs over the adapter too.
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>
#include <vtr/web_host/ntp_service.hpp>

#include "hyperv_link.hpp"
#include "twin.hpp"

using hello_twin::four;
using hello_twin::hyperv_console;
using hello_twin::twin;
using namespace vtr;
using namespace vtr::time;

namespace {
bool said(std::string_view text) { return hyperv_console.find(text) != std::string::npos; }

// The adapter taken away, and offered again 5 s later.
void replace_adapter(twin& t) {
  auto& link = *t.sim.link;
  link.hypervisor.rescind(link.port.device);
  (void)t.sim.run_until([] { return false; }, seconds(5));
  CHECK(!link.network.nic.running());
  link.hypervisor.add(link.port.device);
}
} // namespace

TEST_CASE("hello-web twin on Hyper-V: the pages, the clock and /metrics go over the adapter") {
  twin t(1, {}, four);
  REQUIRE(t.started == 0);
  CHECK(said("vmbus: version 6.0\n"));
  CHECK(said("network: NetVSC 6.1, 02:00:00:00:00:02, link up\n"));
  auto& link = *t.sim.link;
  const auto in = link.frames_in, out = link.frames_out;
  CHECK_EQ(t.request("/items/1").code, 200);
  CHECK(link.frames_in > in);
  CHECK(link.frames_out > out);
  REQUIRE(t.synchronize());
  CHECK_EQ(t.request("/now").code, 200);
  CHECK_EQ(t.request("/metrics").code, 200);
  CHECK_EQ(link.network.losses(), 0u);
  CHECK_EQ(link.link_changes, 0u);
}

TEST_CASE("hello-web twin on Hyper-V: the host's time is read at boot, and refused by its reason") {
  twin t(4);
  REQUIRE(t.started == 0);
  auto& link = *t.sim.link;
  CHECK(said("time: from the Hyper-V host's clock, in place of the RTC\n"));
  REQUIRE(link.host_time && link.host_time->has_value());
  const instant now = link.loop.now();
  CHECK_EQ((*link.host_time)->unix_ns_at(now), link.clock.unix_ns_at_zero + now.ns);
  // How long a boot would take, and what it would say, on a host that gives none.
  const auto ask = [&] {
    const instant start = link.loop.now();
    link.ask_time();
    REQUIRE(t.sim.run_until([&] { return link.host_time.has_value(); }, seconds(10)));
    CHECK(!link.host_time->has_value());
    return link.loop.now() - start;
  };
  link.clock.timeless = true;
  CHECK(ask() <= milliseconds(2010));
  CHECK(said("time: none until NTP's: VMBus: the host did not answer in time\n"));
  link.hypervisor.rescind(link.clock.device);
  (void)t.sim.run_until([] { return false; }, seconds(5));
  CHECK(ask() <= milliseconds(1));
  CHECK(said("time: none until NTP's: Hyper-V offers no time service\n"));
  CHECK_EQ(t.request("/items/1").code, 200);
}

TEST_CASE("hello-web twin on Hyper-V: an adapter taken away and offered again serves on") {
  twin t(2, {}, four);
  REQUIRE(t.started == 0);
  REQUIRE(t.synchronize());
  CHECK_EQ(t.request("/").code, 200);
  replace_adapter(t);
  auto& link = *t.sim.link;
  CHECK(t.sim.run_until([&] { return link.network.nic.running(); }, seconds(70)));
  CHECK_EQ(link.network.losses(), 1u);
  CHECK_EQ(link.network.recoveries(), 1u);
  CHECK_EQ(link.link_changes, 2u);
  CHECK_EQ(t.request("/items/1").code, 200);
  CHECK_EQ(t.request("/now").code, 200);
  CHECK_EQ(link.resets, 0u);
}

TEST_CASE("hello-web twin on Hyper-V: another adapter in the first one's place serves on, with "
          "its own address") {
  twin t(3, {}, four);
  REQUIRE(t.started == 0);
  CHECK_EQ(t.request("/").code, 200);
  auto& link = *t.sim.link;
  link.port.mac[5] ^= 1;
  replace_adapter(t);
  CHECK(t.sim.run_until([&] { return link.network.nic.running(); }, seconds(70)));
  CHECK_EQ(t.request("/items/1").code, 200);
  REQUIRE(t.synchronize()); // the servers answer the new address
  CHECK_EQ(t.request("/now").code, 200);
  CHECK_EQ(link.network.recoveries(), 1u);
  CHECK_EQ(link.resets, 0u);
}

TEST_CASE("hello-web twin on Hyper-V: a host that keeps the adapter's channel resets the machine, "
          "once, after a minute") {
  twin t(5);
  REQUIRE(t.started == 0);
  auto& link = *t.sim.link;
  link.hypervisor.mute.insert(vtr::hyperv::channel_message_type::gpadl_teardown);
  link.port.say_rndis({3, 12, 0}); // the adapter halts
  constexpr std::string_view why =
      "cannot go on: the host keeps the network adapter's channel; a reset in 60 s\n";
  REQUIRE(t.sim.run_until([&] { return said(why); }, seconds(70)));
  (void)t.sim.run_until([] { return false; }, seconds(58));
  CHECK_EQ(link.resets, 0u);
  (void)t.sim.run_until([] { return false; }, seconds(3));
  CHECK_EQ(link.resets, 1u);
  (void)t.sim.run_until([] { return false; }, seconds(200));
  CHECK_EQ(link.resets, 1u);
  link.hypervisor.mute.clear();
}
