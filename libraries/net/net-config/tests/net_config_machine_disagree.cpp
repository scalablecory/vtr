// A machine that was told of three name servers which do not agree: whose word it takes, and how
// long that takes (vtr/dns/detail/next_question.hpp has the rule, dns_rule_test its model; here it
// runs through the resolver, the stack and the cable).
#include "machine_lab.hpp"
#include <array>
#include <span>
#include <vtr/dns/resolver.hpp>

namespace {
using reply = dns::testing::server_script::reply;
using dns::status;

// What one of them is like, for the name that is looked up.
enum class like : std::uint8_t { knows, says_no, fails, silent };
constexpr std::array all_kinds = {like::knows, like::says_no, like::fails, like::silent};

constexpr io::ipv6_address told_of(std::uint16_t i) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 0,
                                       static_cast<std::uint16_t>(0x53 + i));
}
constexpr io::ipv6_address answer_of(std::uint16_t i) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 1, i);
}
void make(dns::testing::server_script& script, like what, std::uint16_t i) {
  script.hosts = {};
  if (what == like::knows)
    script.hosts[0] = {.name = "shop.example", .address6 = answer_of(i)};
  script.mode = what == like::fails    ? reply::server_failure
                : what == like::silent ? reply::silent
                                       : reply::answer;
}

struct disagreeing : office_machine {
  std::array<dns::testing::server_script*, 3> server{};
  std::array<net::testing::office::own_name_server*, 3> own{}; // the first has none
  disagreeing() {
    office.dhcp.tells_name_server = false;
    office.dhcp6.now = manner::silent;
    office.router6 = net::testing::office::router::prefix;
    office.router_name_servers = 3;
    server[0] = &office.name_server;
    for (std::uint16_t i = 1; i < 3; ++i) {
      own[i] = &office.add_name_server(told_of(i));
      server[i] = &own[i]->script;
    }
  }
};
struct looked {
  status code = status::timed_out;
  io::ipv6_address address{};
  double seconds = 0;
};
task<looked> looks_up(machine_type& net) {
  // The machine has its address first, so that the time is that of the servers.
  auto names = net.resolver();
  (void)co_await names.resolve("www.example.com", dns::family::ipv6);
  const time::instant began = net.loop().now();
  const auto found = co_await names.resolve("shop.example", dns::family::ipv6);
  looked made{found.code, {}, since(net, began)};
  if (found.count != 0)
    made.address = found.v6(0);
  co_return made;
}
looked ask(disagreeing& in) {
  return net::run(in.net, [](auto& on) { return looks_up(on); });
}
} // namespace

TEST_CASE(
    "machine: of three name servers that disagree, the word of the first that can say counts, "
    "in every mixture") {
  int mixtures = 0;
  for (const like a : all_kinds)
    for (const like b : all_kinds)
      for (const like c : all_kinds)
        for (const bool slowly : {false, true}) {
          disagreeing in;
          const std::array what = {a, b, c};
          for (std::uint16_t i = 0; i < 3; ++i)
            make(*in.server[i], what[i], i);
          in.own[1]->delay = slowly ? 300_ms : time::duration{};
          const looked got = ask(in);
          std::uint16_t first = 0; // the plain way to say the rule
          while (first < 3 && what[first] != like::knows && what[first] != like::says_no)
            ++first;
          if (first == 3) {
            CHECK(got.code != status::ok && got.code != status::no_such_name);
          } else if (what[first] == like::knows) {
            CHECK(got.code == status::ok);
            CHECK(got.address == answer_of(first));
          } else {
            CHECK(got.code == status::no_such_name);
          }
          ++mixtures;
        }
  CHECK_EQ(mixtures, 128);
}
