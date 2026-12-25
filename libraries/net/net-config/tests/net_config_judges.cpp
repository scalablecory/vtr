// net_config_test: the plain functions under the address objects: what a client's counters say,
// the words for it, and the lists of name servers.
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/detail/dhcp_part.hpp>
#include <vtr/net_config/detail/question_log.hpp>
#include <vtr/net_config/detail/router_servers.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::address_trouble;
using net::testing::office;
using time::seconds;

TEST_CASE("net-config: each trouble has words of its own") {
  constexpr int count = static_cast<int>(address_trouble::not_sent) + 1;
  for (int i = 0; i < count; ++i) {
    const std::string_view words = describe(static_cast<address_trouble>(i));
    CHECK(!words.empty());
    for (int j = 0; j < i; ++j)
      CHECK(words != describe(static_cast<address_trouble>(j)));
  }
}

TEST_CASE("net-config: each of a DHCP client's counters is judged as what it means") {
  using stats = dhcp::client_stats;
  using dhcp::state;
  struct row {
    std::uint64_t stats::* counter;
    state asked_in;
    std::optional<address_trouble> means;
  };
  for (const row& each : {
           row{&stats::send_no_buffer, state::selecting, address_trouble::no_buffer},
           row{&stats::receive_no_buffer, state::selecting, address_trouble::no_buffer},
           row{&stats::declines, state::requesting, address_trouble::taken},
           row{&stats::addresses_lost, state::renewing, address_trouble::taken},
           row{&stats::naks, state::requesting, address_trouble::refused},
           row{&stats::naks, state::renewing, address_trouble::taken_back},
           row{&stats::unusable_acks, state::requesting, address_trouble::unusable},
           row{&stats::expirations, state::rebinding, address_trouble::lease_over},
           row{&stats::send_errors, state::selecting, address_trouble::not_sent},
           row{&stats::receive_errors, state::selecting, address_trouble::not_sent},
           row{&stats::send_short_buffer, state::selecting, address_trouble::not_sent},
           row{&stats::offers, state::selecting, std::nullopt},
           row{&stats::acks, state::requesting, std::nullopt},
           row{&stats::ignored, state::selecting, address_trouble::strange_messages},
           row{&stats::ignored, state::requesting, address_trouble::unconfirmed},
           row{&stats::discovers, state::requesting, address_trouble::unconfirmed},
           row{&stats::discovers, state::selecting, address_trouble::silence},
       }) {
    stats before, after;
    before.*each.counter = 3;
    after.*each.counter = 4;
    CHECK(net::detail::judge_dhcp(before, after, each.asked_in) == each.means);
    // What was counted before does not count.
    const auto quiet = net::detail::judge_dhcp(after, after, state::selecting);
    CHECK(quiet == address_trouble::silence);
  }
}

TEST_CASE("net-config: each of a DHCPv6 client's counters is judged as what it means") {
  using stats = dhcp6::client_stats;
  using dhcp6::state;
  struct row {
    std::uint64_t stats::* counter;
    state asked_in;
    std::optional<address_trouble> means;
  };
  for (const row& each : {
           row{&stats::send_no_buffer, state::soliciting, address_trouble::no_buffer},
           row{&stats::receive_no_buffer, state::soliciting, address_trouble::no_buffer},
           row{&stats::address_refused, state::requesting, address_trouble::no_room},
           row{&stats::declines, state::requesting, address_trouble::taken},
           row{&stats::withdrawn, state::renewing, address_trouble::taken_back},
           row{&stats::no_binding, state::renewing, address_trouble::taken_back},
           row{&stats::expirations, state::rebinding, address_trouble::lease_over},
           row{&stats::send_errors, state::soliciting, address_trouble::not_sent},
           row{&stats::receive_errors, state::soliciting, address_trouble::not_sent},
           row{&stats::send_short_buffer, state::soliciting, address_trouble::not_sent},
           row{&stats::no_addresses, state::soliciting, address_trouble::none_left},
           row{&stats::advertises, state::soliciting, std::nullopt},
           row{&stats::replies, state::requesting, std::nullopt},
           row{&stats::ignored, state::soliciting, address_trouble::strange_messages},
           row{&stats::solicits, state::requesting, address_trouble::unconfirmed},
           row{&stats::solicits, state::soliciting, address_trouble::silence},
       }) {
    stats before, after;
    before.*each.counter = 3;
    after.*each.counter = 4;
    CHECK(net::detail::judge_dhcp6(before, after, each.asked_in) == each.means);
    CHECK(net::detail::judge_dhcp6(after, after, state::soliciting) == address_trouble::silence);
  }
}

TEST_CASE("net-config: at most three name servers are kept, each once and in order") {
  using address = io::ipv4_address;
  net::name_server_list<address> list;
  CHECK(list.empty());
  CHECK(list.add(address{1}));
  CHECK(!list.add(address{1}));
  CHECK(list.add(address{2}));
  net::name_server_list<address> same = list;
  CHECK(same == list);
  CHECK(list.add(address{3}));
  CHECK(!(same == list));
  CHECK(!list.add(address{4}));
  CHECK_EQ(list.size(), 3u);
  std::uint32_t next = 1;
  for (const address each : list)
    CHECK_EQ(each.value, next++);
}

namespace {
io::ipv6_address numbered(std::uint16_t last) {
  return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, last);
}
std::string list_of(const net::detail::router_servers& servers) {
  net::name_server_list<io::ipv6_address> list;
  servers.add_to(list);
  std::string all;
  for (const auto& each : list)
    all += static_cast<char>('0' + each.bytes[15]);
  std::ranges::sort(all);
  return all;
}
} // namespace

TEST_CASE("net-config: a router's name server is kept until its time is over or it is taken "
          "back (RFC 8106 5.1, 6.2)") {
  office office;
  sync::event changed(office.loop);
  net::detail::router_servers servers(office.loop, changed);
  const io::ipv6_address one[] = {numbered(1)}, two[] = {numbered(2)}, three[] = {numbered(3)},
                         four[] = {numbered(4)};
  servers.told(one, 100);
  servers.told(two, 50);
  servers.told(three, 0xffffffff);
  CHECK_EQ(list_of(servers), "123");
  servers.told(two, 10); // told again: its time is another, and it is there once
  CHECK_EQ(list_of(servers), "123");
  servers.told(four, 30); // no room: the one whose time is over first goes
  CHECK_EQ(list_of(servers), "134");
  servers.told(one, 0);
  CHECK_EQ(list_of(servers), "34");
  servers.told(two, 0); // taken back without being there
  CHECK_EQ(list_of(servers), "34");
  office.run_for(seconds(29));
  CHECK_EQ(list_of(servers), "34");
  office.run_for(seconds(2));
  CHECK_EQ(list_of(servers), "3");
  office.run_for(seconds(1'000'000)); // for ever is for ever
  CHECK_EQ(list_of(servers), "3");
  servers.clear();
  CHECK_EQ(list_of(servers), "");
}

TEST_CASE("net-config: the timer of a gone object fires no more") {
  office office;
  sync::event changed(office.loop);
  auto servers = std::make_unique<net::detail::router_servers>(office.loop, changed);
  const io::ipv6_address one[] = {numbered(1)};
  servers->told(one, 10);
  servers.reset();
  office.run_for(seconds(20));
}

TEST_CASE("net-config: of more name servers than there is room for, a router's first are kept") {
  office office;
  sync::event changed(office.loop);
  net::detail::router_servers servers(office.loop, changed);
  const io::ipv6_address five[] = {numbered(5), numbered(4), numbered(3), numbered(2), numbered(1)};
  servers.told(five, 100);
  CHECK_EQ(list_of(servers), "345");
  servers.told(five, 0); // and all of them can be taken back
  CHECK_EQ(list_of(servers), "");
}
