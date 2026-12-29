// The search for a rate, against made-up servers of which it is known what they compute at each
// rate, and the search for the server's process in the kernel's lists.
#include "../server_process.hpp"
#include "../share.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using state = load::share_search::state;

namespace {

// The share that a server uses at a rate; the look's number for one that changes.
using server = std::function<double(double rate, int look)>;

struct answer {
  state end;
  double rate;
  int looks;
};

// `most` is what the server does without a rate.
answer search(double wanted, double most, const server& used, double full_share) {
  load::share_search it(wanted, most, full_share);
  int looks = 0;
  while (it.now() == state::looking) {
    ++looks;
    REQUIRE(looks <= load::share_search::most_looks);
    const double done = std::min(it.rate(), most);
    it.looked(std::min(1.0, used(done, looks)), done >= it.rate());
  }
  return {it.now(), it.rate(), looks};
}

constexpr double shares[] = {0.05, 0.25, 0.5, 0.75, 0.9};

} // namespace

TEST_CASE("load: the rate for a share is found when each request costs the same") {
  for (const double wanted : shares) {
    const answer found =
        search(wanted, 40'000, [](double rate, int) { return rate / 40'000; }, 1.0);
    CHECK(found.end == state::found);
    CHECK_EQ(found.looks, 1);
    CHECK(std::abs(found.rate - wanted * 40'000) < 1);
  }
}

TEST_CASE("load: it is found when a request costs less in a full server, and with a base load") {
  // At a low rate each request wakes the server; at a high one it takes many at a time.
  for (const double power : {0.4, 0.6, 0.8})
    for (const double wanted : shares) {
      const auto used = [&](double rate, int) { return std::pow(rate / 90'000, power); };
      const answer found = search(wanted, 90'000, used, 1.0);
      CHECK(found.end == state::found);
      CHECK(std::abs(used(found.rate, 0) - wanted) <= load::share_search::near_enough);
      CHECK(found.looks <= 8);
    }
  // 10 % go to something else.
  const auto busy = [](double rate, int) { return 0.1 + 0.9 * rate / 5000; };
  for (const double wanted : {0.25, 0.5, 0.75}) {
    const answer found = search(wanted, 5000, busy, 1.0);
    CHECK(found.end == state::found);
    CHECK(std::abs(busy(found.rate, 0) - wanted) <= load::share_search::near_enough);
  }
}

TEST_CASE("load: it is found though the looks differ, and though the server becomes faster") {
  random::generator dice({5, 1});
  int settled = 0;
  for (int i = 0; i < 200; ++i) {
    const double wanted = shares[1 + i % 3];
    // Each look is up to 2 points off.
    const answer found = search(
        wanted, 20'000,
        [&](double rate, int) {
          return std::pow(rate / 20'000, 0.7) + (static_cast<double>(dice.below(401)) - 200) / 1e4;
        },
        1.0);
    settled += found.end == state::found ? 1 : 0;
    CHECK(std::abs(std::pow(found.rate / 20'000, 0.7) - wanted) <= 0.045);
  }
  CHECK(settled >= 198);
  // It compiles its code while it is looked at: from the third look on a request costs half.
  const answer faster = search(
      0.5, 20'000, [](double rate, int look) { return rate / (look < 3 ? 6000 : 12'000); }, 1.0);
  CHECK(faster.end == state::found);
  CHECK(std::abs(faster.rate - 6000) < 300);
}

TEST_CASE("load: a share that the server does not get to is told as such") {
  // A database lets it do 1,000 a second, at 30 %.
  const auto waits = [](double rate, int) { return 0.3 * rate / 1000; };
  CHECK(search(0.75, 1000, waits, 0.3).end == state::too_little);
  CHECK_EQ(search(0.75, 1000, waits, 0.3).looks, 0);
  CHECK(search(0.25, 1000, waits, 0.3).end == state::found);
  // It got there without a rate, and no more: the rates that would be needed are not held.
  CHECK(search(0.5, 1000, waits, 0.5).end == state::too_little);
  // Something else in the server takes more than the share.
  CHECK(search(
            0.25, 1000, [](double rate, int) { return 0.4 + rate / 2000; }, 0.9)
            .end == state::too_much);
}

TEST_CASE("load: one look at which the server fell behind does not end the search, two do") {
  load::share_search it(0.75, 1000, 1.0);
  const double first = it.rate();
  it.looked(0.4, false);
  CHECK(it.now() == state::looking);
  CHECK_EQ(it.rate(), first);
  it.looked(0.6, true);
  CHECK(it.rate() > first);
  it.looked(0.4, false);
  CHECK(it.now() == state::looking);
  it.looked(0.4, false);
  CHECK(it.now() == state::too_little);
}

TEST_CASE("load: a share that jumps ends the search with the nearest rate") {
  // Under 5,000 a second one share, over it another.
  const auto jumps = [](double most, double under, double over) {
    const answer found =
        search(0.5, most, [=](double rate, int) { return rate < 5000 ? under : over; }, 1.0);
    CHECK(found.end == state::unsettled);
    CHECK_EQ(found.looks, load::share_search::most_looks);
    return found.rate;
  };
  // Whichever side the last look is on.
  for (const double most : {7'000.0, 9'000.0, 10'000.0, 12'000.0, 15'000.0}) {
    CHECK(jumps(most, 0.2, 0.71) >= 5000);
    CHECK(jumps(most, 0.29, 0.8) < 5000);
  }
}

TEST_CASE("load: the listening socket is the one that the kernel would choose") {
  const std::string head = "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when "
                           "retrnsmt   uid  timeout inode\n";
  const auto line = [](const std::string& at, const char* does, int socket) {
    return "   0: " + at + " 00000000:0000 " + does +
           " 00000000:00000000 00:00000000 00000000  1000        0 " + std::to_string(socket) +
           " 1 0000000000000000 100 0 0 10 0\n";
  };
  const std::string everywhere6(32, '0');
  const std::string tcp = head + line("0100007F:1F90", "0A", 11) + line("00000000:1F90", "0A", 12) +
                          line("0100007F:1F90", "01", 13) + line("0100007F:1F91", "0A", 14) +
                          line("00000000:0050", "0A", 15) + line("00000000:0050", "0A", 16);
  const std::string tcp6 = head + line(everywhere6 + ":1F90", "0A", 21) +
                           line("00000000000000000000000001000000:1F90", "0A", 22) +
                           line(everywhere6 + ":1BB0", "0A", 23);
  using sockets = std::vector<std::uint64_t>;
  const auto v4 = [&](std::uint8_t last, std::uint16_t port) {
    return load::listening_at(
        io::ipv6_endpoint(io::ipv4_endpoint(io::ipv4_address::from_octets(127, 0, 0, last), port)),
        tcp, tcp6);
  };
  const auto v6 = [&](std::uint16_t port) {
    return load::listening_at(io::ipv6_endpoint(io::ipv6_address::loopback(), port), tcp, tcp6);
  };
  CHECK(v4(1, 8080) == sockets{11});
  CHECK(v4(2, 8080) == sockets{12});
  CHECK(v4(1, 80) == (sockets{15, 16})); // one for each of the server's processes
  CHECK(v4(1, 7088) == sockets{23});     // a socket for both families
  CHECK(v6(8080) == sockets{22});
  CHECK(v6(80).empty()); // that one is for IPv4 alone
  CHECK(v4(1, 9).empty());
  CHECK(load::listening_at(io::ipv6_endpoint(io::ipv6_address::loopback(), 8080), "",
                           head + "   0: 12:3 x\n   1: " + std::string(32, 'G') + ":1F90 a 0A\n")
            .empty());
}
