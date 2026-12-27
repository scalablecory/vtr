// Random machines: adapters that come and go, a host that falls silent and answers late, networks
// one after another whose programs talk, end and fail. Whatever happens, no memory goes to somebody
// else while the host has it (the host model looks), no frame has another adapter's address, and
// when all is well again the next network works.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/hyperv/disk_controller.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
namespace hv = vtr::hyperv;

namespace {

using machine_type = net::machine<hv::network_adapter>;
using kind = hv::channel_message_type;
struct programs_own {};

const io::ipv6_endpoint lab(io::ipv4_endpoint(net::testing::addr(77), 7001));

struct world {
  random::seeded_source chance;
  net::testing::office office;
  io::cancel_source close;
  std::optional<hv::testing::board> board;
  std::vector<hv::testing::netvsp*> all; // the adapters, in their order
  unsigned wrong_address = 0;            // frames
  bool there = false, calm = false;

  explicit world(std::uint64_t seed) : chance(seed) {}

  std::uint64_t below(std::uint64_t limit) {
    std::uint64_t value = 0;
    REQUIRE(chance.fill(std::as_writable_bytes(std::span(&value, 1))));
    return value % limit;
  }
  void add(bool same_address) {
    if (there)
      return;
    board->add_adapter(same_address && !all.empty());
    there = true;
    hv::testing::netvsp& added = board->adapter();
    all.push_back(&added);
    added.device.on_packet = [this, &added, before = added.device.on_packet](
                                 hv::testing::vmbus_host& host, hv::testing::host_channel& channel,
                                 const hv::testing::host_packet& packet) {
      const std::size_t old = added.sent.size();
      before(host, channel, packet);
      for (std::size_t i = old; i < added.sent.size(); ++i)
        if (std::memcmp(added.sent[i].data() + 6, added.mac.data(), 6) != 0)
          ++wrong_address;
    };
  }
  void take() {
    if (there)
      board->take_adapter();
    there = false;
  }
  void heal() {
    board->host.mute.clear();
    board->host.late.clear();
    board->host.answers_rescinded = true;
    board->host.closes_after = {};
    for (hv::testing::netvsp* each : all) {
      each->mute_rndis.clear();
      each->hold_sends = false;
      each->release_sends();
    }
  }
  // One thing that somebody does to the machine.
  void step() {
    hv::testing::vmbus_host& host = board->host;
    switch (below(13)) {
    case 0:
    case 1:
      take();
      break;
    case 2:
    case 3:
      add(below(2) != 0);
      break;
    case 4:
      if (!all.empty())
        all.back()->hold_sends = true;
      break;
    case 5:
      for (hv::testing::netvsp* each : all) {
        each->hold_sends = false;
        each->release_sends();
      }
      break;
    case 6:
      if (!all.empty())
        all.back()->mute_rndis = {8}; // the keepalive
      break;
    case 7:
      host.mute.insert(std::array{kind::gpadl_teardown, kind::gpadl_header, kind::open}[below(3)]);
      break;
    case 8:
      host.answers_rescinded = below(2) != 0;
      break;
    case 9:
      host.closes_after = time::milliseconds(static_cast<std::int64_t>(below(900)));
      break;
    case 12:
      if (there)
        board->adapter().say_link(below(2) != 0);
      break;
    default:
      heal();
    }
  }
  // Up to seven of them in the next `span`.
  void plan(time::duration span) {
    for (std::uint64_t left = below(8); left != 0; --left)
      board->after(span / 1000 * static_cast<std::int64_t>(below(1000)), [this] {
        if (board && !calm)
          step();
      });
  }
};

// Talks to the lab for `span`, and then ends or fails.
task<void> life(world& in, machine_type& on, time::duration span, bool fails) {
  const time::instant end = on.loop().now() + span;
  while (on.loop().now() < end) {
    try {
      auto stream = co_await on.connect(lab);
      std::array<std::byte, 512> room{};
      for (int i = 0; stream && i < 3; ++i) {
        auto out = lease::borrow(room);
        out.commit(room.size());
        const auto sent = co_await stream->write(std::move(out), {}, io::write_option::flush);
        if (!sent.status)
          break;
      }
    } catch (const failure&) {
      // No network, or not any more.
    }
    (void)co_await on.loop().sleep_for(
        time::milliseconds(static_cast<std::int64_t>(in.below(900)) + 1));
  }
  if (fails)
    throw programs_own{};
}
task<bool> has_address(machine_type& on) {
  for (int i = 0; i < 1200 && !on.own_address(); ++i)
    (void)co_await on.loop().sleep_for(100_ms);
  co_return on.own_address().has_value();
}
task<void> swallow(net::stack& at, io::cancel_token stop) {
  auto door = at.tcp6_listen(lab.port());
  std::array<std::byte, 64> room;
  while (auto guest = co_await door.accept(stop)) {
    try {
      while (true) {
        const auto got = co_await guest->read(lease::borrow(room), stop);
        if (!got.status || *got.status == 0)
          break;
      }
    } catch (const failure&) {
      // It went without a word.
    }
  }
}

// One network, with up to two programs. False when it ended with frames at the host.
bool one_network(world& in) {
  std::optional<machine_type> net;
  try {
    net.emplace(*in.board, net::machine_config{.hostname = "pc"});
  } catch (const failure&) {
    in.heal(); // the host did not let go of the last one
    return true;
  }
  for (std::uint64_t left = in.below(3); left != 0; --left) {
    const time::duration span =
        time::seconds(static_cast<std::int64_t>(in.below(1 + in.below(150))));
    in.plan(span + 6_s);
    const bool fails = in.below(4) == 0;
    try {
      net::run(*net, [&](machine_type& on) { return life(in, on, span, fails); });
    } catch (const programs_own&) {
      // As it was to be.
    }
    if (in.below(3) == 0)
      in.step();
  }
  net.reset();
  for (const hv::testing::netvsp* each : in.all)
    if (each->sends_held() != 0)
      return false;
  return true;
}

// Whether a machine lives as it should. Leaves the world as it is: its child process ends.
bool lives(std::uint64_t seed) {
  using router = net::testing::office::router;
  world& in = *new world(seed);
  in.office.loop.spawn(swallow(in.office.add_machine(77), in.close.token()));
  in.office.router6 = std::array{router::none, router::prefix, router::managed}[in.below(3)];
  in.board.emplace(in.office, hv::testing::board_options{.has_adapter = false});
  std::optional<hv::disk_controller> disk;
  if (in.below(3) == 0)
    disk.emplace(in.board->vm());
  if (in.below(4) != 0)
    in.add(false);
  for (std::uint64_t left = 1 + in.below(4); left != 0; --left) {
    if (in.below(4) == 0)
      in.step();
    if (!one_network(in)) {
      std::fputs("frames are with the host after the network's end\n", stderr);
      return false;
    }
  }
  if (in.below(2) != 0) {
    in.calm = true;
    in.heal();
    if (in.there && in.board->adapter().media != 0)
      in.board->adapter().say_link(true);
    in.add(false);
    net::machine net(*in.board, {.hostname = "pc"});
    if (!net::run(net, has_address)) {
      std::fprintf(stderr, "no address when all is well: %s\n", in.board->card().why_gone());
      return false;
    }
  }
  disk.reset();
  in.board.reset(); // looks at what the host has against the machine
  if (in.wrong_address != 0)
    std::fputs("a frame has another adapter's address\n", stderr);
  return in.wrong_address == 0;
}

} // namespace

TEST_CASE("board: random machines give no page away and work again when all is well") {
  for (std::uint64_t seed = 1; seed <= 200; ++seed) {
    const bool well = testing::holds_in_child([seed] { return lives(seed); }, 30);
    if (!well)
      std::printf("seed %llu\n", static_cast<unsigned long long>(seed));
    CHECK(well);
  }
}
