// A network program on the simulated Hyper-V host (testing/board.hpp): the contract of
// net::network, an adapter that is taken away and another that comes, the host's wish, and how a
// board begins and ends.
#include <array>
#include <cpuid.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/hyperv/disk_controller.hpp>
#include <vtr/hyperv/error.hpp>
#include <vtr/hyperv/guest_error.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv_board/board.hpp> // it compiles on a desk too
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/testing/much_faster.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
namespace hv = vtr::hyperv;

namespace {

using machine_type = net::machine<hv::network_adapter>;
static_assert(net::board<hv::board> && net::board<hv::testing::board>);
static_assert(net::changing_card<hv::network_adapter>);

struct pc {
  net::testing::office office;
  hv::testing::board board;
  machine_type net;
  explicit pc(const hv::testing::board_options& how = {})
      : board(office, how), net(board, {.hostname = "pc"}) {}
};

double seconds_of(time::duration span) { return static_cast<double>(span.ns) / 1e9; }

constexpr std::uint16_t lab_port = 7001;
inline const io::ipv6_endpoint lab(io::ipv4_endpoint(net::testing::addr(77), lab_port));

// Sends each byte back, to one guest after another.
task<void> echo(net::stack& at, io::cancel_token stop) {
  auto door = at.tcp6_listen(lab_port);
  std::array<std::byte, 64> room;
  while (auto guest = co_await door.accept(stop)) {
    try {
      while (true) {
        auto got = co_await guest->read(lease::borrow(room), stop);
        if (!got.status || *got.status == 0)
          break;
        const auto sent =
            co_await guest->write(std::move(got.buffer), stop, io::write_option::flush);
        if (!sent.status)
          break;
      }
    } catch (const failure&) {
      // It went without a word.
    }
  }
}
struct pc_with_lab : pc {
  io::cancel_source close;
  explicit pc_with_lab(const hv::testing::board_options& how = {}) : pc(how) {
    office.loop.spawn(echo(office.add_machine(77), close.token()));
  }
  ~pc_with_lab() {
    close.request_cancel();
    // The board's loop turns the office's, as the machine is a part of both.
    net::run(net, [](auto& on) -> task<void> { (void)co_await on.loop().sleep_for(1_s); });
  }
};

// Whether the lab sends the byte back.
template <class Stream>
task<bool> asks(Stream& on, char what) {
  std::array<std::byte, 1> room{std::byte(what)};
  auto out = lease::borrow(room);
  out.commit(1);
  const auto sent = co_await on.write(std::move(out), {}, io::write_option::flush);
  if (!sent.status)
    co_return false;
  room[0] = {};
  const auto got = co_await on.read(lease::borrow(room));
  co_return got.status && *got.status == 1 && room[0] == std::byte(what);
}

// The contract's fixture: the machine has its address before each case.
struct contract : pc {
  auto& network() noexcept { return net; }
  io::ipv6_address own_address() noexcept { return *net.own_address(); }
  std::uint16_t closed_port() noexcept { return 7; }
  bool run(task<void> work) {
    net::run(net, [&](auto& on) { return after_address(on, std::move(work)); });
    return true;
  }
  static task<void> after_address(auto& on, task<void> work) {
    while (!on.own_address() || on.tcp_ip().ipv6_link_local().is_any())
      (void)co_await on.loop().sleep_for(100_ms);
    co_await std::move(work);
  }
};

// The DHCP client asks whether somebody has the address before it takes it (RFC 5227).
constexpr time::duration has_address_after = 8_s;
task<void> sleep(auto& on, time::duration span) { (void)co_await on.loop().sleep_for(span); }

} // namespace

TEST_CASE("board: a machine on Hyper-V keeps the contract of a network") {
  for (const char* name : net::testing::network_case_names) {
    contract fixture;
    const auto report = net::testing::run_network_case(fixture, name);
    if (!report.ok())
      std::printf("%s: line %d: %s\n", name, report.line, report.expr);
    CHECK(report.ok());
  }
}

TEST_CASE("board: its machine tells the processor's instructions for AES-GCM") {
  const crypto::cpu_features has = net::machine<hv::network_adapter>::crypto_features();
  CHECK_EQ(has.aes, __builtin_cpu_supports("aes") != 0);
  CHECK_EQ(has.clmul, __builtin_cpu_supports("pclmul") && __builtin_cpu_supports("ssse3"));
}

TEST_CASE("board: its processor is asked for its instructions once") {
  volatile unsigned leaf = 1;
  volatile bool seen = false;
  CHECK(testing::much_faster([&] { seen = hv::network_adapter::crypto_features().aes; },
                             [&] {
                               unsigned a = 0, b = 0, c = 0, d = 0;
                               seen = __get_cpuid(leaf, &a, &b, &c, &d) != 0 && c != 0;
                             }));
}

TEST_CASE(
    "board: an adapter that is taken away is a cable that was out, and what is new works with "
    "the next one") {
  pc_with_lab in;
  struct seen {
    bool before = false, during = true, aborted = false, after = false;
  };
  const auto across = [](machine_type& on, pc& at) -> task<seen> {
    seen all;
    auto open = co_await on.connect(lab);
    all.before = co_await asks(*open, 'a');
    at.board.take_adapter();
    co_await sleep(on, 2_s);
    all.during = on.has_cable();
    at.board.add_adapter();
    try {
      (void)co_await asks(*open, 'b');
    } catch (const failure& ended) {
      all.aborted = ended.is(errc::connection_aborted);
    }
    auto again = co_await on.connect(lab);
    all.after = co_await asks(*again, 'c');
    co_return all;
  };
  const seen all = net::run(in.net, [&](machine_type& on) { return across(on, in); });
  CHECK(all.before);
  CHECK(!all.during);
  CHECK(all.aborted); // it is another computer to the network now
  CHECK(all.after);
  CHECK_EQ(in.board.card().adapters(), std::uint64_t{2});
}

TEST_CASE("board: with the same address the open connections go on") {
  pc_with_lab in;
  const auto across = [](machine_type& on, pc& at) -> task<bool> {
    auto open = co_await on.connect(lab);
    const bool before = co_await asks(*open, 'a');
    at.board.take_adapter();
    co_await sleep(on, 1_s);
    at.board.add_adapter(true);
    const bool after = co_await asks(*open, 'b');
    co_return before&& after;
  };
  CHECK(net::run(in.net, [&](machine_type& on) { return across(on, in); }));
}

TEST_CASE("board: a machine without an adapter waits for the first") {
  pc_with_lab in({.has_adapter = false});
  in.board.after(4_s, [&] { in.board.add_adapter(); });
  const auto once = [](machine_type& on) -> task<double> {
    const auto began = on.loop().now();
    auto open = co_await on.connect(lab);
    CHECK(co_await asks(*open, 'a'));
    co_return seconds_of(on.loop().now() - began);
  };
  const double took = net::run(in.net, once);
  CHECK(took >= 4);
  CHECK(took < 4 + seconds_of(has_address_after));
}

TEST_CASE("board: the program ends when somebody shuts the machine down") {
  pc in;
  in.board.after(7_s, [&] { in.board.power.ask(hv::testing::shutdown_service::restart); });
  const auto began = in.net.loop().now();
  const hv::power_wish wish =
      net::run(in.net, [&](machine_type&) { return hv::shutdown_requested(in.board.vm()); });
  CHECK(wish == hv::power_wish::restart);
  CHECK(seconds_of(in.net.loop().now() - began) >= 7);
  CHECK(seconds_of(in.net.loop().now() - began) < 9); // no timer of the board's is waited for
  CHECK(in.board.told().empty());                     // nor told of
}

TEST_CASE("board: one network after another, and a disk controller beside them") {
  net::testing::office office;
  hv::testing::board board(office);
  hv::disk_controller controller(board.vm());
  for (int i = 0; i < 2; ++i) {
    net::machine net(board, {.hostname = "pc"});
    for (int j = 0; j < 2; ++j) {
      const bool has = net::run(net, [](auto& on) -> task<bool> {
        co_await sleep(on, has_address_after);
        co_return on.own_address().has_value();
      });
      CHECK(has);
    }
  }
  CHECK_EQ(board.card().adapters(), std::uint64_t{1}); // it stays between them
}

TEST_CASE("board: a host that does not answer is the constructor's failure, with its reason") {
  net::testing::office office;
  std::optional<hv::testing::board> board;
  std::string said;
  const auto began = office.network.w.now();
  try {
    board.emplace(office, hv::testing::board_options{.prepare = [](hv::testing::vmbus_host& host) {
                    host.mute.insert(hv::channel_message_type::initiate_contact);
                  }});
  } catch (const io_failure& why) {
    CHECK(why.is(hv::guest_error::bus_silent));
    said = why.what();
  }
  CHECK_EQ(said, std::string(hv::describe(hv::guest_error::bus_silent)));
  CHECK(seconds_of(office.network.w.now() - began) < 15);
}

// Calls `change` once the machine has its address, and ends after `then`.
task<void> with_address(auto& on, const auto& change, time::duration then = {}) {
  co_await sleep(on, has_address_after);
  change();
  co_await sleep(on, then);
}

TEST_CASE("board: frames that the host still sends are waited for, and then the machine leaves so "
          "that they come back") {
  // The host completes the sends after a while, or not before the machine leaves.
  for (const double after : {0.5, 1000.0}) {
    net::testing::office office;
    hv::testing::board board(office);
    {
      net::machine net(board, {.hostname = "pc"});
      const auto hold = [&] {
        board.adapter().hold_sends = true;
        board.after({static_cast<std::int64_t>(after * 1e9)}, [&] {
          board.adapter().hold_sends = false;
          board.adapter().release_sends();
        });
      };
      net::run(net, [&](auto& on) { return with_address(on, hold); });
      CHECK(board.adapter().sends_held() != 0); // the last words of the network
    }
    // And the next network works, on the bus or joining it anew.
    net::machine net(board, {.hostname = "pc"});
    board.adapter().hold_sends = false;
    const bool has = net::run(net, [](auto& on) -> task<bool> {
      co_await sleep(on, has_address_after);
      co_return on.own_address().has_value();
    });
    CHECK(has);
    CHECK_EQ(board.card().adapters(), after < 1 ? std::uint64_t{1} : std::uint64_t{2});
  }
}

TEST_CASE(
    "board: a host that keeps the network's frames even after the leave ends the program with "
    "a sentence") {
  const auto end = [](bool keeps) {
    net::testing::office office;
    hv::testing::board board(office);
    net::machine net(board, {.hostname = "pc"});
    const auto keep = [&] {
      board.adapter().hold_sends = keeps;
      if (keeps)
        for (const auto each : {hv::channel_message_type::unload, hv::channel_message_type::close,
                                hv::channel_message_type::gpadl_teardown})
          board.host.mute.insert(each);
    };
    net::run(net, [&](auto& on) { return with_address(on, keep); });
  };
  const auto [ended, said] = testing::panics_with([&] { end(true); });
  CHECK(ended);
  CHECK(said.contains("the host still has frames of it"));
  end(false);
}

TEST_CASE("board: after a host that kept the adapter's memory, the next network has one again") {
  net::testing::office office;
  hv::testing::board board(office);
  {
    net::machine net(board, {.hostname = "pc"});
    const auto fall_silent = [&] {
      board.adapter().mute_rndis = {8}; // the keepalive
      board.host.mute = {hv::channel_message_type::gpadl_teardown};
    };
    net::run(net, [&](auto& on) { return with_address(on, fall_silent, time::seconds(120)); });
    CHECK(!board.card().ready());
  }
  board.adapter().mute_rndis.clear();
  board.host.mute.clear();
  net::machine net(board, {.hostname = "pc"});
  const bool has = net::run(net, [](auto& on) -> task<bool> {
    co_await sleep(on, has_address_after);
    co_return on.own_address().has_value();
  });
  CHECK(has);
  CHECK(board.card().ready());
}

TEST_CASE("board: its machine runs no other program") {
  net::testing::office office;
  hv::testing::board board(office);
  const auto [ended, said] =
      testing::panics_with([&] { board.vm().run([]() -> task<void> { co_return; }()); });
  CHECK(ended);
  CHECK(said.contains("a machine runs one program at a time"));
}
