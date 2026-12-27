// A board without memory for a coroutine: each block that joining the bus again or off() asks for
// is refused in its turn, alone and with all that follow. Whatever is refused, the board says so by
// out_of_space, goes on when there is memory again, and ends.
#include <cstddef>
#include <optional>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;
namespace hv = vtr::hyperv;
using vtr::refused_frames::refuse_nth;

namespace {

using machine_type = net::machine<hv::network_adapter>;

task<void> until(machine_type& on, io::cancel_token off) {
  (void)co_await on.loop().sleep_until(time::instant::max(), off);
}
task<void> sleep(machine_type& on, time::duration span) {
  (void)co_await on.loop().sleep_for(span);
}

// A network at whose end the host has frames of it, so that the machine leaves the bus.
void one_network_and_leave(hv::testing::board& board) {
  net::machine net(board, {.hostname = "pot"});
  board.after(20_s, [&] { board.adapter().hold_sends = true; });
  net::run(net, [](machine_type& on) { return sleep(on, 21_s); });
}
// Whether a device on the board hears of "Shut Down".
bool hears(hv::testing::board& board) {
  net::machine net(board, {.hostname = "pot"});
  const io::cancel_token off = board.off();
  board.after(30_s, [&] { board.power.ask(); });
  net::run(net, [&](machine_type& on) { return until(on, off); });
  return off.requested();
}

} // namespace

TEST_CASE("board: memory refused anywhere while it joins the bus again is told, and it goes on") {
  for (const std::size_t count : {std::size_t{1}, refuse_nth::every_later}) {
    std::size_t turns = 0, failed = 0;
    for (std::size_t n = 1; n < 100; ++n) {
      net::testing::office office;
      hv::testing::board board(office);
      (void)board.off();
      one_network_and_leave(board);
      REQUIRE(!board.vm().running());
      board.adapter().hold_sends = false;
      std::size_t refused = 0;
      {
        const refuse_nth refusal(n, count);
        try {
          const net::machine net(board, {.hostname = "pot"});
          CHECK(board.vm().running()); // or it is told
        } catch (const out_of_space&) {
          ++failed;
        }
        refused = refusal.refused();
      }
      if (refused == 0)
        break;
      ++turns;
      if (n % 2 == 0) // and with the others the board ends here
        CHECK(hears(board));
    }
    CHECK(turns >= 3);
    CHECK(turns < 99);
    CHECK(failed >= 3);
  }
}

TEST_CASE("board: off() that listens already takes no memory") {
  net::testing::office office;
  hv::testing::board board(office);
  (void)board.off();
  const refuse_nth refusal(1, refuse_nth::every_later);
  (void)board.off();
  CHECK_EQ(refusal.refused(), 0u);
}

TEST_CASE("board: off() without memory says so, and works when there is some") {
  std::size_t failed = 0, turns = 0;
  for (std::size_t n = 1; n < 100; ++n) {
    net::testing::office office;
    hv::testing::board board(office);
    std::size_t refused = 0;
    {
      const refuse_nth refusal(n);
      try {
        (void)board.off();
      } catch (const out_of_space&) {
        ++failed;
      }
      refused = refusal.refused();
    }
    if (refused == 0)
      break;
    ++turns;
    CHECK(hears(board));
  }
  CHECK(failed >= 2); // the listener, and its first coroutine
  CHECK(turns < 99);
}
