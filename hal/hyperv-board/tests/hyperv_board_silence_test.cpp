// What a board makes of a host that does not answer, from one network to the next, and of what a
// program leaves behind when its network ends (testing/board.hpp).
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
namespace hv = vtr::hyperv;

namespace {

using machine_type = net::machine<hv::network_adapter>;
using kind = hv::channel_message_type;

task<void> sleep(machine_type& on, time::duration span) {
  (void)co_await on.loop().sleep_for(span);
}
task<bool> has_address(machine_type& on, time::duration within) {
  const time::instant end = on.loop().now() + within;
  while (on.loop().now() < end) {
    co_await sleep(on, 100_ms);
    if (on.own_address())
      co_return true;
  }
  co_return false;
}
// Whether another network on the board comes to its address, as on a machine that just started.
bool next_works(hv::testing::board& board) {
  net::machine net(board, {.hostname = "pc"});
  return net::run(net, [](machine_type& on) { return has_address(on, 30_s); });
}

// A datagram each tenth of a second, until somebody shuts the machine down.
task<void> talks(machine_type& on, hv::testing::board& board) {
  const io::cancel_token never;
  auto socket = on.bind(io::ipv6_endpoint(io::ipv4_endpoint({}, 9999)));
  std::array<std::byte, 64> room{};
  for (int i = 0; i < 600; ++i) {
    auto out = lease::borrow(room);
    out.commit(room.size());
    (void)co_await socket.send_to(
        std::move(out), io::ipv6_endpoint(io::ipv4_endpoint(net::testing::addr(1), 9)), never);
    co_await sleep(on, 100_ms);
  }
  (void)co_await hv::shutdown_requested(board.vm());
}

} // namespace

TEST_CASE("board: frames that went with an adapter come back when the machine leaves, however much "
          "later the network ends") {
  for (const bool another : {true, false}) {
    net::testing::office office;
    hv::testing::board board(office);
    board.host.answers_rescinded = false; // it says nothing of what it took away
    {
      net::machine net(board, {.hostname = "pc"});
      board.after(20_s, [&] { board.adapter().hold_sends = true; });
      board.after(21_s, [&] {
        CHECK(board.adapter().sends_held() != 0);
        board.take_adapter();
      });
      if (another)
        board.after(31_s, [&] { board.add_adapter(); });
      board.after(90_s, [&] { board.power.ask(); });
      net::run(net, [&](machine_type& on) { return talks(on, board); });
      CHECK_EQ(net.own_address().has_value(), false); // it has left
    }
    CHECK(!board.vm().running());
    if (!another)
      board.add_adapter();
    CHECK(next_works(board));
    CHECK(board.vm().running());
  }
}

TEST_CASE("board: a host that left an opening unanswered costs one network, not the next") {
  // The first network ends when the host has been given up, or while it is still waited for.
  for (const time::duration first : {60_s, 3_s}) {
    net::testing::office office;
    hv::testing::board board(office, {.has_adapter = false});
    board.host.mute = {kind::open};
    board.add_adapter();
    {
      net::machine net(board, {.hostname = "pc"});
      net::run(net, [&](machine_type& on) { return sleep(on, first); });
      CHECK_EQ(board.card().adapters(), std::uint64_t{0});
    }
    board.host.mute.clear();
    CHECK(next_works(board));
    CHECK(next_works(board));
    CHECK_EQ(board.card().adapters(), std::uint64_t{1});
  }
}

TEST_CASE("board: a host that is only slow to open is given a second by the next network") {
  net::testing::office office;
  hv::testing::board board(office, {.has_adapter = false});
  board.host.late[kind::open] = 800_ms;
  board.add_adapter();
  {
    net::machine net(board, {.hostname = "pc"});
    net::run(net, [&](machine_type& on) { return sleep(on, 100_ms); });
  }
  const time::instant before = board.vm().loop().now();
  net::machine net(board, {.hostname = "pc"});
  CHECK(board.vm().loop().now() - before > 500_ms);
  CHECK_EQ(board.card().adapters(), std::uint64_t{1});
}

namespace {
task<void> blinks(exec::executor& loop, time::duration span, bool& out_done) {
  (void)co_await loop.sleep_for(span);
  out_done = true;
}
task<void> leaves_a_blinker(machine_type& on, time::duration span, bool& out_done) {
  co_await sleep(on, 10_s);
  (void)start_detached(blinks(on.loop(), span, out_done), nullptr, "blinks");
}
} // namespace

TEST_CASE("board: a coroutine that nobody waits for is waited for as on every machine, told of, "
          "and not woken by the board") {
  net::testing::office office;
  hv::testing::board board(office);
  bool soon = false, late = false;
  {
    net::machine net(board, {.hostname = "pc"});
    net::run(net, [&](machine_type& on) { return leaves_a_blinker(on, 2500_ms, soon); });
    CHECK(soon);
    CHECK(board.told().empty());
  }
  {
    net::machine net(board, {.hostname = "pc"});
    board.after(9_s, [&] {
      board.adapter().hold_sends = true;
      board.host.late[kind::unload] = 3_s;
    });
    net::run(net, [&](machine_type& on) { return leaves_a_blinker(on, 12_s, late); });
    REQUIRE(board.told().size() == 1u);
    CHECK(board.told().front().contains("still sleeps"));
    CHECK(board.adapter().sends_held() != 0); // the last words of the network
  }
  // The network's end took longer than the sleep: a second for the frames, three for the leave.
  CHECK(!board.vm().running());
  CHECK(!late);
  board.adapter().hold_sends = false;
  CHECK(next_works(board));
  CHECK(late); // in the next run
}

namespace {
// Asks for the time in vain, just before it ends with frames that the host holds.
task<void> asks_in_vain(machine_type& on, hv::testing::board& board) {
  co_await sleep(on, 8_s);
  bool told = false;
  try {
    (void)co_await hv::read_host_time(board.vm());
    told = true;
  } catch (const failure&) { // the host does not say
  }
  CHECK(!told);
  board.adapter().hold_sends = true;
}
} // namespace

TEST_CASE("board: a host that was just silent has its time to give a network's frames back") {
  net::testing::office office;
  hv::testing::board board(office);
  hv::testing::host_device clock;
  clock.type = hv::time_sync_class;
  board.host.add(clock); // it never says anything
  for (const time::duration late : {1500_ms, 90_s}) {
    board.host.late[kind::unload] = late;
    {
      net::machine net(board, {.hostname = "pc"});
      net::run(net, [&](machine_type& on) { return asks_in_vain(on, board); });
      CHECK(board.adapter().sends_held() != 0);
    }
    CHECK_EQ(board.adapter().sends_held(), std::size_t{0});
    CHECK(!board.vm().running());
    board.adapter().hold_sends = false;
  }
  CHECK(next_works(board));
}

namespace {
// The program ends by itself, and leaves a coroutine that waits for the host's wish.
task<void> hears_the_wish(hv::guest& vm) { (void)co_await hv::shutdown_requested(vm); }
void leaves_a_listener(bool has_service) {
  net::testing::office office;
  hv::testing::board board(office);
  if (!has_service)
    board.host.rescind(board.power.device);
  net::machine net(board, {.hostname = "pc"});
  net::run(net, [&](machine_type& on) {
    (void)start_detached(hears_the_wish(board.vm()), nullptr, "hears_the_wish");
    return sleep(on, 10_s);
  });
}
} // namespace

TEST_CASE("board: one that ends while a coroutine waits for the host's wish says so") {
  for (const bool has_service : {true, false}) {
    const auto [ended, said] = testing::panics_with([&] { leaves_a_listener(has_service); });
    CHECK(ended);
    CHECK(said.contains("exec::when_any"));
  }
}

namespace {
task<void> waits_until_told(exec::executor& loop, io::cancel_token stop, bool& out_ended) {
  (void)co_await loop.sleep_until(time::instant::max(), stop);
  out_ended = true;
}
} // namespace

TEST_CASE("board: a coroutine that was told to end just before the board does so") {
  net::testing::office office;
  io::cancel_source stop;
  bool ended = false;
  {
    hv::testing::board board(office);
    {
      net::machine net(board, {.hostname = "pc"});
      net::run(net, [&](machine_type& on) {
        (void)start_detached(waits_until_told(board.vm().loop(), stop.token(), ended), nullptr,
                             "waits_until_told");
        board.after(9_s, [&] { board.adapter().hold_sends = true; });
        return sleep(on, 10_s);
      });
    }
    REQUIRE(!board.vm().running()); // so the board's end has nothing to leave
    stop.request_cancel();
    CHECK(!ended);
  }
  CHECK(ended);
}

TEST_CASE("board: two machines are two clients to a DHCPv6 server") {
  net::testing::office office;
  office.router6 = net::testing::office::router::managed;
  for (const std::uint8_t number : {std::uint8_t{200}, std::uint8_t{201}}) {
    hv::testing::board board(office, {.number = number});
    net::machine net(board, {.hostname = "pc"});
    net::run(net, [](machine_type& on) { return sleep(on, 70_s); });
    REQUIRE(!office.dhcp6.clients.empty());
    CHECK(office.dhcp6.clients.back() == dhcp6::duid::from_mac(net.tcp_ip().mac()));
  }
  CHECK_EQ(office.dhcp6.clients.size(), 2u);
}

TEST_CASE("board: a second network beside the first is refused with a sentence") {
  net::testing::office office;
  hv::testing::board board(office);
  {
    net::machine net(board, {.hostname = "pc"});
    const auto [ended, said] =
        testing::panics_with([&] { net::machine second(board, {.hostname = "pc"}); });
    CHECK(ended);
    CHECK(said.contains("one network at a time"));
  }
  CHECK(next_works(board));
}
