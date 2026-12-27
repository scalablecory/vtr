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
#include <vtr/coro/detached.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/hyperv/disk_controller.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/hyperv/time_sync.hpp>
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
  // Of a machine with company: a disk, a clock that never answers, and coroutines beside the
  // program that wait for the host, those that nobody waits for until `over`.
  std::optional<hv::testing::storvsp> store;
  hv::testing::scsi_disk plate;
  hv::testing::host_device clock;
  io::cancel_source over;
  int beside = 0;

  explicit world(std::uint64_t seed) : chance(seed) { clock.type = hv::time_sync_class; }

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
    if (store) {
      store->hold = false;
      store->release();
    }
  }
  time::duration up_to(std::uint64_t milliseconds) {
    return time::milliseconds(static_cast<std::int64_t>(below(milliseconds)) + 1);
  }
  // One thing that somebody does to a machine with company.
  void step_beside() {
    switch (below(5)) {
    case 0:
      store->hold = true;
      break;
    case 1:
      store->hold = false;
      store->release();
      break;
    case 2:
      board->host.late[kind::unload] = up_to(3000);
      break;
    case 3:
      board->host.late[kind::open] = up_to(1500);
      break;
    default:
      board->power.ask();
    }
  }
  // One thing that somebody does to the machine.
  void step() {
    if (store && below(4) == 0) {
      step_beside();
      return;
    }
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

// What waits for the host beside the program.
struct counted {
  explicit counted(int& all) noexcept : all_(all) { ++all_; }
  counted(const counted&) = delete;
  counted& operator=(const counted&) = delete;
  ~counted() { --all_; }

private:
  int& all_;
};
task<void> hears_the_wish(world& in, io::cancel_token stop) {
  const counted here(in.beside);
  try {
    (void)co_await hv::shutdown_requested(in.board->vm(), stop);
  } catch (const failure&) { // no memory
  }
}
task<void> asks_the_time(world& in, exec::executor& loop, std::uint64_t times,
                         io::cancel_token stop) {
  const counted here(in.beside);
  for (; times != 0 && !stop.requested(); --times) {
    try {
      (void)co_await hv::read_host_time(in.board->vm());
    } catch (const failure&) { // the host does not say
    }
    (void)co_await loop.sleep_for(in.up_to(3000), stop);
  }
}
task<void> reads(world& in, hv::disk_controller& controller, exec::executor& loop,
                 std::uint64_t times, io::cancel_token stop) {
  const counted here(in.beside);
  hv::storvsc_disk disk(controller, {});
  for (; times != 0 && !stop.requested(); --times) {
    try {
      if (!controller.running())
        co_await controller.start();
      co_await disk.open(in.board->vm());
      for (int i = 0; i < 20 && !stop.requested(); ++i) {
        const auto got = co_await disk.read_blocks(in.below(8), 8, in.board->vm().pages(1), stop);
        if (!got.status)
          break;
        (void)co_await loop.sleep_for(in.up_to(400), stop);
      }
    } catch (const failure&) { // no disk, or not any more
    }
    (void)co_await loop.sleep_for(in.up_to(3000), stop);
  }
}
task<void> life_in_scope(world& in, machine_type& on, hv::disk_controller* disk,
                         time::duration span, bool fails, exec::open_scope& scope) {
  if (in.below(2) != 0)
    scope.start(hears_the_wish(in, scope.token()));
  if (in.below(3) == 0)
    scope.start(asks_the_time(in, on.loop(), 1 + in.below(4), scope.token()));
  if (disk != nullptr && in.below(3) != 0)
    scope.start(reads(in, *disk, on.loop(), 1 + in.below(40), scope.token()));
  co_await life(in, on, span, fails);
  scope.cancel();
}
// life() with company: in a scope, spawned with an end of its own, or left to itself.
task<void> life_in_company(world& in, machine_type& on, hv::disk_controller* disk,
                           time::duration span, bool fails) {
  exec::executor& drivers = in.board->vm().loop();
  if (in.below(4) == 0)
    (void)start_detached(hears_the_wish(in, in.over.token()), nullptr, "hears_the_wish");
  if (in.below(4) == 0)
    (void)start_detached(asks_the_time(in, drivers, 1 + in.below(3), in.over.token()), nullptr,
                         "asks_the_time");
  if (in.below(4) == 0 && !fails)
    on.loop().spawn(asks_the_time(in, on.loop(), 1, {}));
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return life_in_scope(in, on, disk, span, fails, scope); });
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
bool one_network(world& in, hv::disk_controller* disk) {
  std::optional<machine_type> net;
  try {
    net.emplace(*in.board, net::machine_config{.hostname = "pc"});
  } catch (const failure&) {
    in.heal(); // the host did not let go of the last one
    return true;
  }
  if (in.store && in.below(3) == 0)
    (void)in.board->off(); // listens from now on, beside hears_the_wish()
  for (std::uint64_t left = in.below(3); left != 0; --left) {
    const time::duration span =
        time::seconds(static_cast<std::int64_t>(in.below(1 + in.below(150))));
    in.plan(span + 6_s);
    const bool fails = in.below(4) == 0;
    try {
      net::run(*net, [&](machine_type& on) {
        return in.store ? life_in_company(in, on, disk, span, fails) : life(in, on, span, fails);
      });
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
bool lives(std::uint64_t seed, bool has_company) {
  using router = net::testing::office::router;
  world& in = *new world(seed);
  in.office.loop.spawn(swallow(in.office.add_machine(77), in.close.token()));
  in.office.router6 = std::array{router::none, router::prefix, router::managed}[in.below(3)];
  in.board.emplace(in.office, hv::testing::board_options{.has_adapter = false});
  std::optional<hv::disk_controller> disk;
  if (has_company) {
    in.store.emplace(in.board->host);
    in.store->attach(in.plate, 0);
    if (in.below(4) != 0)
      in.board->host.add(in.store->device);
    if (in.below(4) != 0)
      in.board->host.add(in.clock);
  }
  if (in.below(3) == 0)
    disk.emplace(in.board->vm());
  if (in.below(4) != 0)
    in.add(false);
  for (std::uint64_t left = 1 + in.below(4); left != 0; --left) {
    if (in.below(4) == 0)
      in.step();
    if (!one_network(in, disk ? &*disk : nullptr)) {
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
  in.over.request_cancel();
  in.board.reset(); // looks at what the host has against the machine
  if (in.wrong_address != 0)
    std::fputs("a frame has another adapter's address\n", stderr);
  if (in.beside != 0)
    std::fputs("a coroutine is left after the board\n", stderr);
  return in.wrong_address == 0 && in.beside == 0;
}

#ifdef __OPTIMIZE__
constexpr std::uint64_t machines = 200;
#else
constexpr std::uint64_t machines = 50; // each takes seven times as long
#endif

void all_live(bool have_company) {
  for (std::uint64_t seed = 1; seed <= machines; ++seed) {
    const bool well = testing::holds_in_child([=] { return lives(seed, have_company); }, 30);
    if (!well)
      std::printf("seed %llu\n", static_cast<unsigned long long>(seed));
    CHECK(well);
  }
}

} // namespace

TEST_CASE("board: random machines give no page away and work again when all is well") {
  all_live(false);
}

TEST_CASE("board: so do those whose programs wait for the host beside the network") {
  all_live(true);
}
