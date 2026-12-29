// The desk as a board of net::machine: what it needs of the computer, Ctrl-C as its switch, and one
// network after another. Runs in a network namespace with the TAP device desk0
// (tools/netns/run_in_netns.py).
#include "desk_lab.hpp"

#include <csignal>
#include <optional>
#include <sys/resource.h>
#include <vtr/desk/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace desk_lab;

namespace {

static_assert(net::board<desk::board> && net::board<desk::plain_board>);
static_assert(net::machine_card<desk::network_card>); // a board of the program's own may have it
static_assert(net::knowing_card<desk::board_card>);

std::vector<std::string> printed;
void keep(std::string_view line) noexcept { printed.emplace_back(line); }

::sighandler_t handler_of(int signal) {
  struct ::sigaction now{};
  ::sigaction(signal, nullptr, &now);
  return now.sa_handler;
}

// A program's own handler, which only counts.
volatile std::sig_atomic_t presses = 0;
void count_press(int) { presses = presses + 1; }

// The machine's network, up to the token.
template <class Board>
void run_until(Board& board, io::cancel_token off, bool& ended) {
  net::machine net(board, {.hostname = "plant"});
  net::run(net, [&](auto& on) -> task<void> {
    return [](auto& its, io::cancel_token stop, bool& over) -> task<void> {
      while (!stop.requested())
        (void)co_await its.loop().sleep_for(time::seconds(60), stop);
      over = true;
    }(on, off, ended);
  });
}

} // namespace

TEST_CASE("desk board: its machine tells the processor's instructions for AES-GCM") {
  const crypto::cpu_features has = net::machine<desk::board_card>::crypto_features();
#if defined(__x86_64__)
  CHECK_EQ(has.aes, __builtin_cpu_supports("aes") != 0);
#else
  CHECK_EQ(has.aes, has.clmul);
#endif
}

TEST_CASE("desk board: Ctrl-C ends the program's work, and the network ends after it") {
  for (const int signal : {SIGINT, SIGTERM}) {
    bool ended = false;
    desk::board board(device);
    CHECK(!board.off().requested());
    ::raise(signal); // before the program waits, or while it does: it is not lost
    const time::instant before = now();
    run_until(board, board.off(), ended);
    CHECK(ended);
    CHECK(now() - before < time::seconds(2));
  }
}

TEST_CASE("desk board: Ctrl-C wakes a program that sleeps") {
  desk::board board(device);
  bool ended = false;
  const pid_t presser = ::fork();
  if (presser == 0) {
    ::usleep(300'000);
    ::kill(::getppid(), SIGINT);
    ::_exit(0);
  }
  const time::instant before = now();
  run_until(board, board.off(), ended);
  CHECK(ended);
  CHECK(now() - before >= time::milliseconds(200));
  CHECK(now() - before < time::seconds(3));
}

TEST_CASE("desk board: a second Ctrl-C or `kill` ends a program that does not end by itself") {
  for (const int second : {SIGINT, SIGTERM}) {
    auto twice = [second] {
      const desk::board board(device);
      ::raise(SIGINT);
      std::fputs("still here\n", stderr);
      ::raise(second);
      std::fputs("never here\n", stderr);
    };
    const testing::child_end end = testing::run_in_child(
        [](void* call) { (*static_cast<decltype(twice)*>(call))(); }, &twice, true);
    CHECK(end.how == testing::child_end::kind::crashed); // ended by the signal
    CHECK(end.text.contains("still here"));
    CHECK(!end.text.contains("never here"));
  }
}

TEST_CASE("desk board: what the process did with the signals is back after the last board") {
  ::signal(SIGINT, &count_press);
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  {
    std::optional<desk::ctrl_c> first(std::in_place, ring);
    desk::ctrl_c second(ring);
    CHECK(handler_of(SIGINT) != &count_press);
    first.reset();
    CHECK(handler_of(SIGINT) != &count_press);
    ::raise(SIGINT);
    CHECK(turn_until(ring, [&] { return second.token().requested(); }));
  }
  CHECK(handler_of(SIGINT) == &count_press);
  CHECK(handler_of(SIGTERM) == SIG_DFL);
  CHECK_EQ(presses, 0);
  ::raise(SIGINT);
  CHECK_EQ(presses, 1);
  ::signal(SIGINT, SIG_DFL);
}

TEST_CASE("desk board: a handler that the program sets meanwhile stays") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  {
    const desk::ctrl_c off(ring);
    ::signal(SIGINT, &count_press);
  }
  CHECK(handler_of(SIGINT) == &count_press);
  ::signal(SIGINT, SIG_DFL);
}

TEST_CASE("desk board: after a press, the handler from before is back at the end") {
  ::signal(SIGINT, &count_press);
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  {
    desk::ctrl_c off(ring);
    ::raise(SIGINT);
    CHECK(turn_until(ring, [&] { return off.token().requested(); }));
    CHECK(handler_of(SIGINT) == SIG_DFL);
  }
  CHECK(handler_of(SIGINT) == &count_press);
  ::signal(SIGINT, SIG_DFL);
}

TEST_CASE("desk board: a switch works also where descriptor 0 is free") {
  CHECK(testing::holds_in_child([] {
    uring::ring ring;
    if (!ring.init())
      return false;
    ::close(0);
    desk::ctrl_c off(ring);
    ::raise(SIGINT);
    return turn_until(ring, [&] { return off.token().requested(); });
  }));
}

TEST_CASE("desk board: a ring without room refuses a switch, and the signals stay as they were") {
  uring::ring ring({nullptr, [](void*, std::size_t) noexcept -> void* { return nullptr; },
                    [](void*, void*, std::size_t) noexcept {}});
  REQUIRE(ring.init().has_value());
  bool refused = false;
  try {
    const desk::ctrl_c off(ring);
  } catch (const io_failure& e) {
    refused = e.is(desk::error::no_room);
  }
  CHECK(refused);
  CHECK(handler_of(SIGINT) == SIG_DFL);
}

TEST_CASE("desk board: one Ctrl-C requests the token of each") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  desk::ctrl_c first(ring), second(ring);
  ::raise(SIGINT);
  CHECK(turn_until(ring, [&] { return first.token().requested(); }));
  CHECK(turn_until(ring, [&] { return second.token().requested(); }));
}

TEST_CASE("desk board: a signal that the process ignores stays ignored") {
  ::signal(SIGINT, SIG_IGN);
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  {
    desk::ctrl_c off(ring);
    ::raise(SIGINT);
    turn(ring, time::milliseconds(20));
    CHECK(!off.token().requested());
    ::raise(SIGTERM);
    CHECK(turn_until(ring, [&] { return off.token().requested(); }));
  }
  CHECK(handler_of(SIGINT) == SIG_IGN);
  ::signal(SIGINT, SIG_DFL);
}

TEST_CASE("desk board: the seventeenth switch is refused, and one that goes makes room") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  std::array<std::optional<desk::ctrl_c>, 16> all;
  for (auto& one : all)
    one.emplace(ring);
  bool refused = false;
  try {
    const desk::ctrl_c more(ring);
  } catch (const io_failure& e) {
    refused = e.is(desk::error::no_room);
  }
  CHECK(refused);
  all[3].reset();
  desk::ctrl_c more(ring);
  ::raise(SIGINT);
  CHECK(turn_until(ring, [&] { return more.token().requested(); }));
}

TEST_CASE("desk board: the plain board leaves the signals alone, and is never switched off") {
  ::signal(SIGINT, &count_press);
  const int before = presses;
  {
    desk::plain_board board(device);
    CHECK(handler_of(SIGINT) == &count_press);
    CHECK(!board.off().can_be_canceled());
    ::raise(SIGINT);
    CHECK_EQ(presses, before + 1);
    io::cancel_source stop;
    stop.request_cancel();
    bool ended = false;
    run_until(board, stop.token(), ended);
    CHECK(ended);
  }
  CHECK(handler_of(SIGINT) == &count_press);
  ::signal(SIGINT, SIG_DFL);
}

TEST_CASE("desk board: a second network follows the first on the same board") {
  desk::plain_board board(device);
  io::cancel_source stop;
  stop.request_cancel();
  for (int i = 0; i < 3; ++i) {
    bool ended = false;
    run_until(board, stop.token(), ended);
    CHECK(ended);
  }
  CHECK_EQ(board.card().stats().opened, 1u);
}

TEST_CASE("desk board: a second network beside the first is a panic that says so") {
  desk::plain_board board(device);
  const auto [panicked, text] = testing::panics_with([&] {
    const net::machine first(board, {.hostname = "one"});
    const net::machine second(board, {.hostname = "two"});
  });
  CHECK(panicked);
  CHECK(text.contains("a second network on it while the first lives"));
}

TEST_CASE("desk board: its lines and its card's go where the program says") {
  printed.clear();
  {
    desk::plain_board board(device, {.mac = {{0x02, 9, 8, 7, 6, 5}}, .print = &keep});
    CHECK(board.card().mac() == (io::mac_address{{0x02, 9, 8, 7, 6, 5}}));
    board.tell("a line");
    shell("ip link set desk0 down");
    fixed_buffer_pool<2048, 4> pool;
    desk::board_card card = board.make_card(pool);
    (void)card.link_changed();
    shell("ip link set desk0 up");
    REQUIRE(printed.size() == 2);
    CHECK_EQ(printed[0], "a line");
    CHECK_EQ(printed[1], "desk0 is down. Turn it on: ip link set desk0 up");
  }
  desk::plain_board silent(device, {.print = nullptr});
  silent.tell("nobody hears it");
}

TEST_CASE("desk board: where Linux gives no io_uring, the refusal says so") {
  CHECK(testing::holds_in_child([] {
    const int next = ::dup(0);
    ::close(next);
    const ::rlimit none{static_cast<rlim_t>(next), static_cast<rlim_t>(next)};
    ::setrlimit(RLIMIT_NOFILE, &none);
    try {
      const desk::plain_board board(device);
    } catch (const io_failure& e) {
      return e.is(desk::error::no_ring);
    }
    return false;
  }));
}
