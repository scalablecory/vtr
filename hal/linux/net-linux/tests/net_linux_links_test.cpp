// The links of a Linux system and the sockets in the group of multicast DNS there, and a name on
// them. For a network namespace that has nothing but one link, home0 with 10.77.0.1/24 and
// fd77::1/64 (tools/netns/run_in_netns.py): the cases change the links. `/sys` stays that of the
// computer there, so no link has a name that a card may have.
#include "poor_system.hpp"

#include <arpa/inet.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <netinet/in.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/neighborhood_contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::system_network;
using net::testing::network_cases::holding;

namespace {
long slept_seconds = 0; // the computer is made to have slept for so long
}
// The C library's, for the whole program.
extern "C" int clock_gettime(::clockid_t which, ::timespec* out) noexcept {
  const long failed = ::syscall(SYS_clock_gettime, which, out);
  if (which == CLOCK_BOOTTIME)
    out->tv_sec += slept_seconds;
  return static_cast<int>(failed);
}

namespace {

// Started by hand it would speak on the computer's real links, so it does nothing there.
const bool in_a_namespace = [] {
  const char* const said = std::getenv("VTR_IN_NETNS");
  if (said == nullptr || std::string_view(said) != "1") {
    std::fputs("net_linux_links_test runs through tools/netns/run_in_netns.py alone\n", stderr);
    std::_Exit(2);
  }
  return true;
}();

constexpr net::link_choice virtual_too{.virtual_links = true}; // a dummy has no device
constexpr auto here = io::ipv4_address::from_octets(10, 77, 0, 1);
const io::ipv6_endpoint
    group4(io::ipv6_address::mapped(io::ipv4_address::from_octets(224, 0, 0, 251)), 5353);
const io::ipv6_endpoint group6(io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb), 5353);

void sh(const std::string& command) {
  if (std::system(command.c_str()) != 0)
    std::printf("failed: %s\n", command.c_str());
}
// A second link for one case. One that failed may have left its own: a REQUIRE runs no destructor.
struct second_link {
  explicit second_link(const std::string& more = "") {
    sh("ip link del guest0 2>/dev/null; ip link add guest0 type dummy && " + more +
       "ip addr add 10.78.0.1/24 dev guest0 && ip link set guest0 up multicast on");
  }
  ~second_link() { sh("ip link del guest0"); }
  second_link(const second_link&) = delete;
  second_link& operator=(const second_link&) = delete;
};

struct contract_fixture {
  auto& network() noexcept { return net; }
  static net::link_choice choice() noexcept { return virtual_too; }
  bool run(task<void> work) {
    net::run(net, [&](auto&) { return std::move(work); });
    return true;
  }
  system_network net;
};

struct seen_links {
  std::array<net::link_info, net::max_links> all{};
  std::size_t count = 0;
  explicit seen_links(net::system_neighborhood& around) : count(around.links(all)) {}
  [[nodiscard]] const net::link_info* with(io::ipv4_address address) const {
    for (std::size_t i = 0; i < count; ++i)
      if (all[i].ipv4 == address)
        return &all[i];
    return nullptr;
  }
};

// How long a busy computer may take for what has to come.
constexpr time::duration patience = 30_s;

// Whether a change is told.
task<bool> told(auto& net, net::system_neighborhood& around, time::duration within = patience) {
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + within);
  co_return co_await around.changed(late.token());
}

// The links once they are `right`, looked at again only when a change is told; when patience ends
// as they are. A link that is set up has no carrier yet: the kernel says so later, up to a second
// or for as long as others keep its lock of links, and gives an address without a question to the
// others (nodad) no sooner.
task<seen_links> settled(auto& net, net::system_neighborhood& around, auto right) {
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + patience);
  seen_links now(around);
  while (!right(now)) {
    const bool news = co_await around.changed(late.token());
    if (!news)
      break;
    now = seen_links(around);
  }
  co_return now;
}
auto links_are(std::size_t count) {
  return [count](const seen_links& now) { return now.count == count; };
}
auto one_with_ipv6(std::size_t addresses) {
  return [addresses](const seen_links& now) {
    return now.count == 1 && now.all[0].ipv6_count == addresses;
  };
}
// Until nothing has been told for a second.
task<void> quiet(auto& net) {
  auto around = net.neighborhood(virtual_too);
  for (bool news = true; news;) {
    (void)around.links({});
    news = co_await told(net, around, 1_s);
  }
}

task<void> follows_changes(auto& net) {
  auto around = net.neighborhood(virtual_too);
  const seen_links first = co_await settled(net, around, one_with_ipv6(2));
  REQUIRE(first.count == 1);
  const net::link_info link = first.all[0];
  CHECK(link.ipv4 == here);
  CHECK_EQ(link.ipv4_prefix, 24);
  REQUIRE(link.ipv6_count == 2);
  CHECK(link.ipv6[0].is_link_local()); // before the other, which the system told first
  CHECK(link.ipv6[1] == io::ipv6_address::from_groups(0xfd77, 0, 0, 0, 0, 0, 0, 1));
  CHECK_EQ(link.ipv6_prefix[1], 64);

  sh("ip addr add 10.77.0.9/24 dev home0"); // a second one: the first is the link's
  bool news = co_await told(net, around);
  CHECK(news);
  CHECK(seen_links(around).all[0].ipv4 == here);
  sh("ip addr del 10.77.0.9/24 dev home0");

  sh("ip link set home0 down");
  news = co_await told(net, around);
  CHECK(news);
  seen_links now = co_await settled(net, around, links_are(0));
  CHECK_EQ(now.count, 0u);
  // A change before the wait is not lost.
  sh("ip link set home0 up && ip addr add fd77::1/64 dev home0 nodad");
  news = co_await told(net, around);
  CHECK(news);
  now = co_await settled(net, around, one_with_ipv6(2));
  CHECK_EQ(now.count, 1u);
  // What links() has shown is no news any more. What the kernel says late of the link is, so once
  // of three times is enough.
  for (int i = 0; i < 3 && news; ++i) {
    sh("ip addr add 10.77.0.9/24 dev home0 && ip addr del 10.77.0.9/24 dev home0");
    CHECK_EQ(seen_links(around).count, 1u);
    news = co_await told(net, around, 1_s);
  }
  CHECK(!news);
}

task<void> only_a_link(auto& net) {
  auto real = net.neighborhood();
  CHECK_EQ(seen_links(real).count, 0u); // neither has a device, as a container's has none
  auto one = net.neighborhood({.only = "guest0"});
  const seen_links links = co_await settled(net, one, links_are(1));
  REQUIRE(links.count == 1);
  CHECK(links.all[0].ipv4 == io::ipv4_address::from_octets(10, 78, 0, 1));
  auto none = net.neighborhood({.only = "guest7"});
  CHECK_EQ(seen_links(none).count, 0u);
  // Of all links, not this computer's own, nor one that has no groups.
  auto all = net.neighborhood(virtual_too);
  sh("ip link set lo multicast on");
  const seen_links both = co_await settled(net, all, links_are(2));
  CHECK_EQ(both.count, 2u);
  sh("ip link set lo multicast off && ip link set guest0 multicast off");
  CHECK_EQ(seen_links(all).count, 1u);
}

// The link of `second_link`, whose IPv6 the system still asks the others about.
task<void> takes_usable_addresses(auto& net) {
  auto around = net.neighborhood({.only = "guest0"});
  const seen_links early = co_await settled(net, around, links_are(1));
  REQUIRE(early.count == 1);
  CHECK_EQ(early.all[0].ipv6_count, 0);
  // Until then there is nothing to send from, which is no failure of the socket.
  auto group = around.join(early.all[0].number);
  std::array<std::byte, 16> sent;
  const auto none = co_await group.send_to(holding(sent, "one"), group6);
  CHECK(!none.status && none.status.error() == io::error::network_unreachable);

  // The machine's own first, then one to be used, and the same of IPv6 with one that is ending.
  sh("ip addr flush dev guest0 && ip addr add 169.254.7.7/16 dev guest0 && "
     "ip addr add 10.78.0.7/24 dev guest0 && ip addr add 10.78.0.8/24 dev guest0 && "
     "ip addr add fd78::2/64 dev guest0 nodad && ip addr add fe80::7/64 dev guest0 nodad && "
     "ip addr add fd78::1/64 dev guest0 nodad preferred_lft 0");
  const seen_links links = co_await settled(net, around, one_with_ipv6(3));
  REQUIRE(links.count == 1);
  const net::link_info& link = links.all[0];
  CHECK(link.ipv4 == io::ipv4_address::from_octets(10, 78, 0, 7));
  CHECK_EQ(link.ipv4_prefix, 24);
  REQUIRE(link.ipv6_count == 3);
  CHECK(link.ipv6[0] == io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7));
  CHECK(link.ipv6[1] == io::ipv6_address::from_groups(0xfd78, 0, 0, 0, 0, 0, 0, 2));
  CHECK(link.ipv6[2] == io::ipv6_address::from_groups(0xfd78, 0, 0, 0, 0, 0, 0, 1));

  // More than there is room for: those to be used stay.
  for (int i = 0; i < static_cast<int>(net::link_info::max_ipv6); ++i)
    sh("ip addr add fd78::1" + std::to_string(i) + "/64 dev guest0 nodad");
  constexpr auto ending = io::ipv6_address::from_groups(0xfd78, 0, 0, 0, 0, 0, 0, 1);
  const seen_links many = co_await settled(net, around, [&](const seen_links& now) {
    return one_with_ipv6(net::link_info::max_ipv6)(now) &&
           !now.all[0].has(ending); // until the last of them is there
  });
  REQUIRE(many.count == 1);
  const net::link_info& full = many.all[0];
  REQUIRE(full.ipv6_count == net::link_info::max_ipv6);
  CHECK(full.ipv6[0].is_link_local());
  CHECK(!full.has(ending));
}

// A link that is set up, has an address and has no carrier does not count. The carrier is told of
// when it comes and when it goes, and the count of its returns is another one then.
task<void> counts_returns(auto& net) {
  auto around = net.neighborhood({.only = "veth0"});
  CHECK_EQ(seen_links(around).count, 0u);
  sh("ip link set veth1 up");
  const seen_links first = co_await settled(net, around, links_are(1));
  REQUIRE(first.count == 1);
  sh("ip link set veth1 down");
  CHECK(co_await told(net, around)); // Asked for: a quick kernel is done before anybody looks.
  const seen_links gone = co_await settled(net, around, links_are(0));
  CHECK_EQ(gone.count, 0u);
  sh("ip link set veth1 up");
  const seen_links then = co_await settled(net, around, links_are(1));
  REQUIRE(then.count == 1);
  CHECK_EQ(then.all[0].number, first.all[0].number);
  CHECK(then.all[0].returns != first.all[0].returns);
}

// What is said on a link is heard on it alone, in either family, also when another program of
// this computer is in the group on both.
task<void> links_are_apart(auto& net) {
  using net::testing::neighborhood_cases::hears;
  auto around = net.neighborhood(virtual_too);
  const seen_links links = co_await settled(net, around, [](const seen_links& now) {
    return now.count == 2 && now.all[0].ipv6_count != 0 && now.all[1].ipv6_count != 0;
  });
  REQUIRE(links.count == 2);
  auto a = around.join(links.with(here)->number);
  auto b = around.join(links.all[links.all[0].ipv4 == here ? 1 : 0].number);
  auto beside = around.join(links.with(here)->number);
  CHECK_EQ(a.local_endpoint().port(), 5353);
  std::array<std::byte, 16> sent;
  for (const io::ipv6_endpoint& group : {group4, group6}) {
    const auto out = co_await a.send_to(holding(sent, "one"), group);
    CHECK(out.status && *out.status == 3);
    const auto heard = co_await hears(net.loop(), beside, "one");
    REQUIRE(heard.has_value());
    CHECK_EQ(heard->port(), 5353);
    CHECK(links.with(here)->has(heard->address()));
    const auto elsewhere = co_await hears(net.loop(), b, "one");
    CHECK(!elsewhere);
  }
  // A link-local address is on every link: the system looked for it on the socket's.
  const io::ipv6_address other = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x99);
  for (const char* const link : {"home0", "guest0"}) {
    auto one = net.neighborhood({.only = link});
    auto asker = one.ask(seen_links(one).all[0].number);
    (void)co_await asker.send_to(holding(sent, "one"), {other, 5353});
    const std::string looked = "ip -6 neigh show nud all to fe80::99 dev ";
    CHECK(std::system((looked + link + " | grep -q .").c_str()) == 0);
  }
}

// A link without IPv6.
task<void> ipv4_alone(auto& net) {
  using net::testing::neighborhood_cases::hears;
  auto around = net.neighborhood({.only = "guest0"});
  const seen_links links = co_await settled(net, around, links_are(1));
  REQUIRE(links.count == 1);
  CHECK_EQ(links.all[0].ipv6_count, 0);
  auto a = around.join(links.all[0].number);
  std::array<std::byte, 16> sent;
  const auto four = co_await a.send_to(holding(sent, "one"), group4);
  CHECK(four.status.has_value());
  const auto heard = co_await hears(net.loop(), a, "one");
  CHECK(heard.has_value());
  const auto six = co_await a.send_to(holding(sent, "one"), group6);
  CHECK(!six.status && six.status.error() == io::error::network_unreachable);
}

// A socket of somebody else on this computer, IPv4, for port 5353.
struct other_program {
  int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  explicit other_program(bool shares) {
    const int on = 1;
    if (shares)
      ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    ::setsockopt(fd, IPPROTO_IP, IP_RECVTTL, &on, sizeof on);
    ::ip_mreq at{.imr_multiaddr = {.s_addr = ::inet_addr("224.0.0.251")},
                 .imr_interface = {.s_addr = ::inet_addr("10.77.0.1")}};
    CHECK(::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &at, sizeof at) == 0);
    ::sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_port = htons(5353);
    CHECK(::bind(fd, reinterpret_cast<const ::sockaddr*>(&any), sizeof any) == 0);
  }
  ~other_program() { ::close(fd); }
  other_program(const other_program&) = delete;
  other_program& operator=(const other_program&) = delete;

  // The TTL of the next datagram, if it is this one; -1: there is none.
  [[nodiscard]] int hears(std::string_view text) const {
    std::array<char, 64> room;
    alignas(::cmsghdr) std::array<char, 64> more;
    ::iovec into{.iov_base = room.data(), .iov_len = room.size()};
    ::msghdr message{};
    message.msg_iov = &into;
    message.msg_iovlen = 1;
    message.msg_control = more.data();
    message.msg_controllen = more.size();
    const ::ssize_t got = ::recvmsg(fd, &message, 0);
    if (got < 0 || std::string_view(room.data(), static_cast<std::size_t>(got)) != text)
      return -1;
    const ::cmsghdr* const first = CMSG_FIRSTHDR(&message);
    int ttl = -1;
    if (first != nullptr && first->cmsg_type == IP_TTL)
      std::memcpy(&ttl, CMSG_DATA(first), sizeof ttl);
    return ttl;
  }
};

// The hop limit with which a datagram of `from` arrives at `to`, an IPv6 address of this computer
// or the group; -1: none does.
task<int> hops_to(auto& from, io::ipv6_endpoint to) {
  const int fd = ::socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  const int on = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
  ::setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof on);
  ::setsockopt(fd, IPPROTO_IPV6, IPV6_RECVHOPLIMIT, &on, sizeof on);
  ::sockaddr_in6 any{};
  any.sin6_family = AF_INET6;
  any.sin6_port = htons(5353);
  CHECK(::bind(fd, reinterpret_cast<const ::sockaddr*>(&any), sizeof any) == 0);
  std::array<std::byte, 16> sent;
  (void)co_await from.send_to(holding(sent, "one"), to);
  alignas(::cmsghdr) std::array<char, 64> more;
  std::array<char, 64> room;
  ::iovec into{.iov_base = room.data(), .iov_len = room.size()};
  ::msghdr message{};
  message.msg_iov = &into;
  message.msg_iovlen = 1;
  message.msg_control = more.data();
  message.msg_controllen = more.size();
  int hops = -1;
  if (::recvmsg(fd, &message, 0) >= 0)
    if (const ::cmsghdr* const first = CMSG_FIRSTHDR(&message);
        first != nullptr && first->cmsg_type == IPV6_HOPLIMIT)
      std::memcpy(&hops, CMSG_DATA(first), sizeof hops);
  ::close(fd);
  co_return hops;
}

// The system's responder has the port for what is sent to this computer, whoever came last.
task<void> beside_a_responder(auto& net) {
  using net::testing::neighborhood_cases::hears;
  const other_program avahi(true);
  auto around = net.neighborhood(virtual_too);
  const unsigned number = seen_links(around).all[0].number;
  auto group = around.join(number);
  auto asker = around.ask(number);
  std::array<std::byte, 16> sent;
  (void)co_await asker.send_to(holding(sent, "to it"), {io::ipv6_address::mapped(here), 5353});
  (void)co_await asker.send_to(holding(sent, "to all"), group4);
  const auto first = co_await hears(net.loop(), group, "to all");
  CHECK(first.has_value());
  CHECK_EQ(avahi.hears("to it"), 255); // RFC 6762 11
  CHECK_EQ(avahi.hears("to all"), 255);
  const auto none = co_await hears(net.loop(), group, "to it");
  CHECK(!none);
  int hops = co_await hops_to(group, group6); // `group` keeps the link in the group
  CHECK_EQ(hops, 255);
  // An answer to one neighbor, whose address says nothing about the link.
  const io::ipv6_address own = seen_links(around).all[0].ipv6[0];
  CHECK(own.is_link_local());
  hops = co_await hops_to(group, {own, 5353});
  CHECK_EQ(hops, 255);
  hops = co_await hops_to(asker, {own, 5353});
  CHECK_EQ(hops, 255);
}

task<void> port_is_kept(auto& net) {
  auto around = net.neighborhood(virtual_too);
  const unsigned number = seen_links(around).all[0].number;
  bool taken = false;
  try {
    auto group = around.join(number);
  } catch (const vtr::state_conflict& e) {
    taken = e.is(vtr::errc::address_in_use);
  }
  CHECK(taken);
  auto asker = around.ask(number); // who asks once has a port of its own
  CHECK(asker.local_endpoint().port() != 5353);
  co_return;
}

// How a wait of a socket ends: with its stop, and with the socket.
task<void> waits_end(auto& net) {
  auto around = net.neighborhood(virtual_too);
  auto group = around.join(seen_links(around).all[0].number);
  std::array<std::byte, 64> room;
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + 20_ms);
  const auto none = co_await group.receive_from(lease::borrow(room), late.token());
  CHECK(!none.status && none.status.error() == io::error::canceled);
  // One byte of room: the rest is cut off, and that is said.
  std::array<std::byte, 16> sent;
  (void)co_await group.send_to(holding(sent, "one"), group4);
  const auto cut = co_await group.receive_from(lease::borrow(std::span(room).first(1)));
  CHECK(cut.status && cut.status->truncated);
  CHECK(cut.buffer.size() == 1);
  bool closed = false;
  const auto close_soon = [](auto& on, auto& it) -> task<void> {
    co_await on.loop().sleep_for(20_ms);
    it.close();
  };
  net.loop().spawn(close_soon(net, group));
  try {
    (void)co_await group.receive_from(lease::borrow(room));
  } catch (const vtr::state_conflict& e) {
    closed = e.is(vtr::errc::closed);
  }
  CHECK(closed);
}

// The whole of it: two programs of this computer, of which one is coffee.
task<void> has_a_name(auto& net) {
  constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};
  net::machine_name name(net, {.hostname = "coffee", .links = virtual_too}, page);
  net::machine_name laptop(net, {.hostname = "laptop", .links = virtual_too});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  REQUIRE(named.has_value());
  CHECK(std::string_view(*named) == "coffee");
  CHECK(name.now().trouble == mdns::trouble::none);
  const auto found = co_await laptop.find("coffee.local");
  CHECK(found && *found == here);
  end.request_cancel();
  co_await net.loop().sleep_for(100_ms);
  const auto gone = co_await laptop.find("coffee.local", 1_s);
  CHECK(!gone && gone.error() == io::error::timed_out);
}

} // namespace

TEST_CASE("net linux links: the system's neighborhood passes the contract suite") {
  net::run([](auto& net) { return quiet(net); }); // one case is that nothing changes
  for (const char* const name : net::testing::neighborhood_case_names) {
    contract_fixture fixture;
    const auto report = net::testing::run_neighborhood_case(fixture, name);
    if (!report.ok())
      std::printf("%s: line %d: %s\n", name, report.line, report.expr);
    CHECK(report.ok());
  }
}

TEST_CASE("net linux links: an address and a link that come and go are told") {
  net::run([](auto& net) { return follows_changes(net); });
}

TEST_CASE("net linux links: a computer that slept is told of, by its clocks") {
  net::run([](auto& net) { return quiet(net); });
  const char* const wrong = net::run([](auto& net) {
    return net::testing::neighborhood_cases::tells_of_a_sleep(net, virtual_too,
                                                              [] { ++slept_seconds; });
  });
  CHECK_EQ(std::string_view(wrong != nullptr ? wrong : ""), "");
}

TEST_CASE("net linux links: only real links count, or the one that is named") {
  const second_link other;
  net::run([](auto& net) { return only_a_link(net); });
}

TEST_CASE("net linux links: addresses that can be used are taken, the lasting ones first") {
  // The system asks the others about a new address, which it does not on a dummy by itself, and a
  // hundred times, so that it is still at it however slow this computer is.
  const second_link other("ip link set guest0 arp on && "
                          "echo 100 > /proc/sys/net/ipv6/conf/guest0/dad_transmits && "
                          "echo 1 > /proc/sys/net/ipv6/conf/guest0/accept_dad && ");
  net::run([](auto& net) { return takes_usable_addresses(net); });
}

TEST_CASE("net linux links: a cable that was out counts as a return") {
  const struct cable {
    cable() {
      // Without IPv6, whose addresses come and go with the carrier, and are news themselves.
      sh("ip link add veth0 type veth peer name veth1 && "
         "echo 1 > /proc/sys/net/ipv6/conf/veth0/disable_ipv6 && "
         "echo 1 > /proc/sys/net/ipv6/conf/veth1/disable_ipv6 && "
         "ip addr add 10.79.0.1/24 dev veth0 && ip link set veth0 up");
    }
    ~cable() { sh("ip link del veth0"); } // also when the case fails: the next ones count links
  } plugged;
  net::run([](auto& net) { return counts_returns(net); });
}

TEST_CASE("net linux links: what is said on one link is heard there alone") {
  const second_link other;
  net::run([](auto& net) { return links_are_apart(net); });
}

TEST_CASE("net linux links: a link without IPv6 has IPv4 alone") {
  const second_link other("ip link set guest0 mtu 1000 && "); // IPv6 needs 1280 (RFC 8200 5)
  net::run([](auto& net) { return ipv4_alone(net); });
}

TEST_CASE("net linux links: the system's responder keeps what is sent to this computer") {
  net::run([](auto& net) { return beside_a_responder(net); });
}

TEST_CASE("net linux links: a program that keeps port 5353 to itself is told of") {
  const other_program selfish(false);
  net::run([](auto& net) { return port_is_kept(net); });
}

TEST_CASE(
    "net linux links: without a descriptor left it says that, and not that the link is gone") {
  CHECK_EQ(net_linux_test::said_in_child([] {
             net::system_network net;
             auto around = net.neighborhood(virtual_too);
             const unsigned number = seen_links(around).all[0].number;
             // The question for a link's name goes through a socket too.
             net_linux_test::refuse(__NR_socket, EMFILE);
             try {
               auto group = around.join(number);
             } catch (const vtr::out_of_space& e) {
               std::fputs(e.is(vtr::errc::no_descriptors) ? "no descriptors" : e.what(), stderr);
             } catch (const vtr::failure& e) {
               std::fputs(e.what(), stderr);
             }
           }),
           "no descriptors");
}

TEST_CASE("net linux links: a wait for a datagram ends with its stop and with its socket") {
  net::run([](auto& net) { return waits_end(net); });
}

TEST_CASE("net linux links: a program on this system is found by its name") {
  net::run([](auto& net) { return has_a_name(net); });
}

TEST_CASE("net linux links: a program on a system without IPv6 is found by its name") {
  sh("echo 1 > /proc/sys/net/ipv6/conf/all/disable_ipv6");
  net::run([](auto& net) { return has_a_name(net); });
  // And without the sockets: a kernel that has none has no address for a link either.
  CHECK_EQ(net_linux_test::said_in_child([] {
             const auto before = testing::failures(); // of the cases above, which the child has too
             if (net_linux_test::no_ipv6_sockets())
               net::run([](auto& net) { return has_a_name(net); });
             if (testing::failures() == before)
               std::fputs("found", stderr);
           }),
           "found");
  sh("echo 0 > /proc/sys/net/ipv6/conf/all/disable_ipv6 && "
     "ip addr add fd77::1/64 dev home0 nodad");
}

TEST_CASE("net linux links: a link is real when it has a device, or stands on one that has") {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / ("vtr_links_" + std::to_string(::getpid()));
  for (const char* const each :
       {"card/device", "bridge/lower_card", "vlan/lower_bridge", "docker/lower_veth9",
        "veth9/upper_docker", "tun", "loop/lower_loop"})
    fs::create_directories(root / each);
  const std::string at = root.string();
  for (const char* const real : {"card", "bridge", "vlan"})
    CHECK(net::detail::has_device(real, at.c_str()));
  for (const char* const other : {"docker", "veth9", "tun", "loop", "nothing"})
    CHECK(!net::detail::has_device(other, at.c_str()));
  fs::remove_all(root);
}
