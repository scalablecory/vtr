// What the person at the machine does and reads: "Shut Down" as a device's switch (board.off()),
// and why there is no network adapter, on the simulated host.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/guest_error.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv_board/detail/adapter_news.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;
namespace hv = vtr::hyperv;

namespace {

using machine_type = net::machine<hv::network_adapter>;

double seconds_of(time::duration span) { return static_cast<double>(span.ns) / 1e9; }
double now_in(const net::testing::office& office) {
  return seconds_of(office.network.w.now() - time::instant{});
}

// A device's program: it runs until it is switched off, whatever board it is on.
task<void> until(machine_type& on, io::cancel_token off) {
  (void)co_await on.loop().sleep_until(time::instant::max(), off);
}
void run_device(hv::testing::board& board) {
  net::machine net(board, {.hostname = "pot"});
  net::run(net, [&](machine_type& on) { return until(on, board.off()); });
}
task<void> sleep(machine_type& on, time::duration span) {
  (void)co_await on.loop().sleep_for(span);
}
task<void> hear_the_wish(hv::guest& vm) { (void)co_await hv::shutdown_requested(vm); }

// How often the board told a line that contains `words`.
std::ptrdiff_t times_told(const hv::testing::board& board, std::string_view words) {
  return std::ranges::count_if(board.told(),
                               [&](const std::string& line) { return line.contains(words); });
}

} // namespace

TEST_CASE("board: \"Shut Down\" switches a device off, and its address goes back") {
  for (const bool restart : {false, true}) {
    net::testing::office office;
    double ended = 0;
    {
      hv::testing::board board(office);
      board.after(60_s, [&] {
        CHECK_EQ(office.dhcp.releases, 0u);
        board.power.ask(restart ? hv::testing::shutdown_service::restart : 0);
      });
      run_device(board);
      ended = now_in(office);
      CHECK_EQ(board.power.status.size(), std::size_t{1}); // one yes
      CHECK(board.wants_restart() == restart);
      CHECK_EQ(board.vm().trouble(), nullptr);
    }
    CHECK(ended >= 60);
    CHECK(ended < 62);
    CHECK_EQ(office.dhcp.releases, 1u);
  }
}

TEST_CASE("board: nobody listens for \"Shut Down\" before a program asks for off()") {
  net::testing::office office;
  hv::testing::board board(office);
  net::machine net(board, {.hostname = "pc"});
  net::run(net, [](machine_type& on) { return sleep(on, 10_s); });
  CHECK_EQ(board.power.opened, 0);
  CHECK(!board.off().requested());
  CHECK(!board.off().requested()); // the second call listens no second time
  net::run(net, [](machine_type& on) { return sleep(on, 10_s); });
  CHECK_EQ(board.power.opened, 1);
}

TEST_CASE("board: a program that asked for off() ends by itself, and nothing waits at the end") {
  for (const bool has_service : {true, false})
    for (const bool answers : {true, false}) {
      net::testing::office office;
      hv::testing::board board(office);
      if (!has_service)
        board.host.rescind(board.power.device);
      net::machine net(board, {.hostname = "pc"});
      const io::cancel_token off = board.off();
      net::run(net, [&](machine_type& on) { return sleep(on, 10_s); });
      CHECK(!off.requested());
      if (!answers) // the leave is in vain, and takes its time
        board.host.mute = {hv::channel_message_type::unload, hv::channel_message_type::close,
                           hv::channel_message_type::gpadl_teardown};
    }
}

TEST_CASE("board: off() still listens when the machine left the bus and joined it again") {
  net::testing::office office;
  hv::testing::board board(office);
  const io::cancel_token off = board.off();
  {
    net::machine net(board, {.hostname = "pot"});
    board.after(20_s, [&] { board.adapter().hold_sends = true; }); // which has it leave
    net::run(net, [](machine_type& on) { return sleep(on, 21_s); });
  }
  CHECK(!board.vm().running());
  CHECK(!off.requested());
  board.adapter().hold_sends = false;
  net::machine net(board, {.hostname = "pot"});
  const double began = now_in(office);
  board.after(30_s, [&] { board.power.ask(); });
  net::run(net, [&](machine_type& on) { return until(on, off); }); // the same token
  CHECK(now_in(office) - began >= 30);
  CHECK(now_in(office) - began < 32);
}

TEST_CASE("board: off() between two networks, when the machine is off the bus") {
  net::testing::office office;
  hv::testing::board board(office);
  {
    net::machine net(board, {.hostname = "pot"});
    board.after(20_s, [&] { board.adapter().hold_sends = true; });
    net::run(net, [](machine_type& on) { return sleep(on, 21_s); });
  }
  REQUIRE(!board.vm().running());
  const io::cancel_token off = board.off();
  CHECK_EQ(board.power.opened, 0);
  board.adapter().hold_sends = false;
  net::machine net(board, {.hostname = "pot"});
  board.after(30_s, [&] { board.power.ask(); });
  net::run(net, [&](machine_type& on) { return until(on, off); });
  CHECK(off.requested());
}

TEST_CASE("board: a wish that came before off() was asked for counts") {
  net::testing::office office;
  hv::testing::board board(office);
  net::machine net(board, {.hostname = "pc"});
  board.after(5_s, [&] { board.power.ask(); });
  net::run(net, [&](machine_type&) { return hear_the_wish(board.vm()); });
  CHECK(board.off().requested());
}

TEST_CASE("board: a machine without memory to listen does so once it has some") {
  net::testing::office office;
  hv::testing::board board(office);
  auto& vm = static_cast<hv::testing::machine&>(board.vm());
  net::machine net(board, {.hostname = "pot"});
  net::run(net, [](machine_type& on) { return sleep(on, 10_s); });
  vm.no_memory = true;
  const io::cancel_token off = board.off();
  board.after(15_s, [&] {
    CHECK_EQ(board.power.opened, 0);
    vm.no_memory = false;
  });
  board.after(25_s, [&] {
    CHECK_EQ(board.power.opened, 1);
    board.power.ask();
  });
  net::run(net, [&](machine_type& on) { return until(on, off); });
  CHECK(off.requested());
}

TEST_CASE("board: it says why there is no network, with the cure, and that there is one again") {
  net::testing::office office;
  hv::testing::board board(office, {.has_adapter = false});
  std::ptrdiff_t at_once = 0, after_it_came = 0;
  board.after(1_s, [&] { at_once = times_told(board, "no network: "); });
  board.after(20_s, [&] { board.add_adapter(); });
  board.after(40_s, [&] {
    after_it_came = times_told(board, "there is a network adapter");
    board.take_adapter();
  });
  board.after(60_s, [&] { board.add_adapter(); });
  board.after(90_s, [&] { board.power.ask(); });
  run_device(board);
  CHECK_EQ(at_once, 1);
  CHECK_EQ(after_it_came, 1);
  CHECK_EQ(times_told(board, "no network: the host offers no network adapter. Add one in Hyper-V "
                             "Manager: Settings, Add Hardware, Network Adapter"),
           1);
  CHECK_EQ(times_told(board, "no network: the network adapter was taken away. Add one"), 1);
  CHECK_EQ(times_told(board, "no network: "), 2);
  CHECK_EQ(times_told(board, "there is a network adapter"), 2);
}

TEST_CASE("board: an adapter without a switch is told of, and one that works is not") {
  net::testing::office office;
  hv::testing::board board(office);
  board.after(10_s, [&] {
    CHECK_EQ(times_told(board, "adapter"), 0);
    board.adapter().say_link(false);
  });
  board.after(30_s, [&] { board.adapter().say_link(true); });
  board.after(50_s, [&] { board.power.ask(); });
  run_device(board);
  CHECK_EQ(times_told(board, "no network: the network adapter is not connected to a switch. Choose "
                             "one in Hyper-V Manager: Settings, Network Adapter, Virtual switch"),
           1);
  CHECK_EQ(times_told(board, "there is a network adapter"), 1);
}

TEST_CASE("board: an adapter that fails again and again is told of once") {
  net::testing::office office;
  hv::testing::board board(office, {.prepare = [](hv::testing::vmbus_host& host) {
                             host.mute.insert(hv::channel_message_type::open);
                           }});
  board.after(600_s, [&] { board.power.ask(); });
  net::machine net(board, {.hostname = "pc"});
  net::run(net, [](machine_type& on) { return sleep(on, 600_s); });
  CHECK_EQ(times_told(board, "the network adapter did not answer in time"), 1);
  CHECK_EQ(times_told(board, "there is a network adapter"), 0);
}
