// The same plant pot in an office that exists only in this program, where an hour takes no time.
// The DHCP server is off for the first hour, and Anna looks at the pot after it.
#include "plant_pot.hpp"

#include <cstdio>
#include <vtr/net_config/testing/neighbor.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>

namespace office_of = vtr::net::testing;
using vtr::time::seconds;

namespace {

struct test_board : office_of::office_board {
  using office_board::office_board;
  vtr::io::cancel_source power;
  vtr::io::cancel_token off() noexcept { return power.token(); }
};

constexpr const char* look_at_it = "GET / HTTP/1.1\r\nHost: pot.local\r\nConnection: close\r\n\r\n";

vtr::task<void> two_hours(office_of::office& office, office_of::neighbor& anna, test_board& board) {
  co_await office.loop.sleep_for(seconds(3600));
  office.dhcp.now = office_of::manner::honest;
  co_await office.loop.sleep_for(seconds(600));
  const auto answer = co_await anna.ask("pot.local", 80, look_at_it);
  std::printf("Anna: %s", answer ? answer->substr(answer->find("\r\n\r\n") + 4).c_str() : "no\n");
  board.power.request_cancel();
}

} // namespace

int main() {
  office_of::office office;
  office_of::neighbor& anna = office.add_neighbor("anna");
  test_board board(office);
  office.dhcp.now = office_of::manner::silent;
  office.loop.spawn(two_hours(office, anna, board));
  run_plant_pot(board);
  for (const std::string& line : board.told())
    std::printf("the pot: %s\n", line.c_str());
}
