// any-drive: a card that is exchanged in a USB reader while the drive is held open. Only the reader
// knows of it. It says "medium changed", or only that it was reset, or its answer is lost on the
// bus. The files that a PC wrote meanwhile are there afterwards.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/storage_rig.hpp>

using namespace vtr;
using usb::testing::status_fault;

namespace {

using contents = std::vector<std::byte>;
constexpr std::uint64_t blocks = 8192;
constexpr std::string_view log_path = "/log.csv", photo_path = "/PHOTO1.JPG";
const std::string photo(5000, 'p');

// Whether the call threw, and what.
struct ending {
  bool done = false, ok = false;
  std::string text{};
};
task<void> watch(task<void> work, ending& out) {
  try {
    co_await std::move(work);
    out.ok = true;
  } catch (const vtr::failure& e) {
    out.text = e.what();
  }
  out.done = true;
}
template <class On>
task<void> load(On& on, std::string_view path, std::string& out) {
  std::vector<char> memory(20'000);
  const auto got = co_await on.load(path, std::span<char>(memory));
  out = got ? std::string(*got) : "(none)";
}

// A PC with the card in it.
struct desk {
  explicit desk(contents& card) : dev({.volatile_cache = false}, card, {}, log) {}
  contents log = contents(1u << 20);
  block::memory_device<> dev;
  any_drive<block::memory_device<>> on{dev};
  bool run(task<void> work) {
    ending out;
    REQUIRE(start_detached(watch(std::move(work), out)));
    while (!out.done && dev.poll()) {
    }
    return out.ok;
  }
  std::string text(std::string_view path) {
    std::string out;
    REQUIRE(run(load(on, path, out)));
    return out;
  }
};

struct sim_bed {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  usb::testing::sim_host hc;
  ~sim_bed() { hc.shutdown(); }
  usb::testing::sim_host& host() { return hc; }
  void plug(usb::testing::standard_function& f) { hc.attach(&f); }
  void unplug() { hc.detach(); }
  task<io::result<usb::speed>> reset_port() { return usb::reset_root_port(hc, ex, {}); }
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int spins = 0; !hook.done; ++spins) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(32) > 0;
      progress |= hc.poll();
      if (progress && spins < 5'000'000)
        continue;
      const time::instant next = ex.next_timer();
      if (progress || next == time::instant::max())
        return false;
      world.wait(next);
    }
    return true;
  }
};

// The reader with a card in it, and a drive for the card.
struct rig : usb::testing::storage_rig<sim_bed> {
  explicit rig(bool removable) : storage_rig({.blocks = blocks, .removable = removable}) {
    contents card(blocks * 512);
    desk shop(card);
    REQUIRE(shop.run(shop.on.erase_and_format()));
    put(card);
    REQUIRE(start().has_value());
  }
  any_drive<device_type> on{drive, {.ours = log_path}};

  ending call(task<void> work) {
    ending out;
    REQUIRE(run(watch(std::move(work), out)));
    return out;
  }
  // The card's bytes, and what it holds from now on.
  contents bytes() {
    contents out(blocks * 512);
    for (const auto* from : {&stick.disk, &stick.cache})
      for (const auto& [lba, block] : *from)
        std::ranges::copy(block, out.begin() + static_cast<std::ptrdiff_t>(lba * 512));
    return out;
  }
  void put(const contents& card) {
    stick.cache.clear();
    stick.disk.clear();
    for (std::size_t lba = 0; lba < blocks; ++lba) {
      const auto from = card.begin() + static_cast<std::ptrdiff_t>(lba * 512);
      stick.disk[lba].assign(from, from + 512);
    }
  }
};

enum class says : std::uint8_t { changed, reset, reset_then_changed, nothing };
constexpr usb::scsi::sense reset{.key = usb::scsi::sense_key::unit_attention,
                                 .code = usb::scsi::code_reset},
    changed{.key = usb::scsi::sense_key::unit_attention, .code = usb::scsi::code_medium_changed};

} // namespace

TEST_CASE("a card that was exchanged in a USB reader keeps what a PC wrote") {
  for (const says how : {says::changed, says::reset, says::reset_then_changed, says::nothing}) {
    rig r(true);
    REQUIRE(r.call(r.on.open()).ok);
    REQUIRE(r.call(r.on.append(log_path, "one\n")).ok);
    contents card = r.bytes();
    {
      desk pc(card);
      REQUIRE(pc.run(pc.on.repair())); // the mark of a drive that is open
      REQUIRE(pc.run(pc.on.append(log_path, "of the PC\n")));
      REQUIRE(pc.run(pc.on.append(photo_path, photo)));
    }
    r.put(card);
    if (how == says::nothing) // the status of the command that would have said it does not arrive
      r.stick.status_faults = {status_fault::phase_error};
    if (how != says::reset)
      r.stick.attentions = {changed};
    if (how == says::reset || how == says::reset_then_changed)
      r.stick.attentions.push_front(reset);
    // Some calls may fail: each says so, and none writes over the PC's.
    int tries = 1;
    while (!r.call(r.on.append(log_path, "two\n")).ok)
      REQUIRE(++tries <= 3);
    REQUIRE(r.call(r.on.close()).ok);
    contents end = r.bytes();
    desk pc(end);
    CHECK_EQ(pc.text(photo_path), photo);
    CHECK_EQ(pc.text(log_path), "one\nof the PC\ntwo\n");
  }
}

TEST_CASE("a stick whose medium stays in it goes on after a reset, and no call fails") {
  rig r(false);
  REQUIRE(r.call(r.on.open()).ok);
  REQUIRE(r.call(r.on.append(log_path, "one\n")).ok);
  r.stick.attentions = {reset};
  CHECK(r.call(r.on.append(log_path, "two\n")).ok);
  CHECK(r.on.is_open());
  REQUIRE(r.call(r.on.close()).ok);
  contents end = r.bytes();
  CHECK_EQ(desk(end).text(log_path), "one\ntwo\n");
}
