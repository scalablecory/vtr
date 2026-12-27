// virtio::disk on a simulated PC: the block contract, a start against each thing that a disk can do
// in it, the limit of a request, a disk that gives up or is pulled out while it works and while
// nobody uses it, interrupts that come, are shared or do not come, and a flush after each kind of
// end. After each case the disk has given back all memory and mappings, does no DMA, and broke no
// rule of the model.
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/card.hpp> // is_card
#include <vtr/virtio/disk.hpp>
#include <vtr/virtio/testing/sim_pc.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <string>

using namespace vtr;
using io::testing::thrown;
using virtio::blk_init_error;
using virtio::disk_error;
using virtio::testing::sim_blk_device;
using virtio::testing::sim_disk_options;

namespace {

using time::microseconds;
using time::milliseconds;
using time::seconds;

// How a call ended: the code (nothing: it worked), the kind that was thrown, its words, and the
// time that it took.
struct ended {
  std::optional<errc> code{};
  thrown kind = thrown::none;
  std::string words{};
  time::duration took{};
};

// A PC, a program's loop, and what each case has at its end.
struct bench {
  using pc_type = virtio::testing::sim_pc<sim::world>;
  using disk_type = virtio::disk<pc_type, exec::executor>;

  explicit bench(const sim_disk_options& first = {}) { pc.add_disk(first); }
  ~bench() {
    disk.shutdown();
    clean();
    for (std::size_t n = 0; n < pc.cards().configuration().size() - network_cards; ++n) {
      for (const char* broken : pc.disk(n).violations)
        std::fprintf(stderr, "  the driver broke a rule: %s\n", broken);
      CHECK(pc.disk(n).violations.empty());
      CHECK(!pc.has_bus(n));
    }
  }
  bench(const bench&) = delete;
  bench& operator=(const bench&) = delete;

  // Nothing is left of the disk.
  void clean() {
    CHECK_EQ(pc.mappings().live, 0);
    CHECK_EQ(pc.mappings().live_static, 0);
    CHECK_EQ(pc.mappings().mismatched, 0);
    CHECK(!pc.has_bus(0));
    CHECK(!disk.running());
  }

  sim::world world{};
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  pc_type pc{world};
  disk_type disk{pc, time};
  virtio::disk_options options{.interrupt = pc.line(0)};
  std::size_t network_cards = 0; // in the last slots
  alignas(4096) std::array<std::byte, 64 * 512> memory{};

  lease block(std::size_t n = 0) {
    return lease::borrow(std::span(memory).subspan((n % 64) * 512, 512));
  }
  void run(task<void> work) { exec::run(time, std::move(work), world, pc, disk); }
  task<void> sleep(time::duration t) { co_await io::pause_until(time, time.now() + t, {}); }

  static void note(ended& how, const failure& e) {
    how.code = e.code();
    how.kind = io::testing::kind_of(e);
    how.words = e.what();
  }
  ended start() { return start(pc.place(0)); }
  ended start(std::optional<pci::address> place) {
    ended how;
    try {
      disk.start(place, options);
    } catch (const failure& e) {
      note(how, e);
    }
    return how;
  }
  task<ended> find(io::cancel_token stop = {}) {
    ended how;
    const time::instant from = time.now();
    auto work = disk.find_medium(stop);
    if (const auto found = co_await std::move(work); !found)
      how.code = found.error();
    how.took = time.now() - from;
    co_return how;
  }
  task<ended> read(std::size_t n = 0) {
    ended how;
    const time::instant from = time.now();
    try {
      const auto r = co_await disk.read_blocks(n, 1, block(n));
      if (!r.status)
        how.code = r.status.error();
    } catch (const failure& e) {
      note(how, e);
    }
    how.took = time.now() - from;
    co_return how;
  }
  task<ended> write(io::block_write durability = io::block_write::none) {
    ended how;
    try {
      std::ranges::fill(std::span(memory).subspan(3 * 512, 512), std::byte{0x5a});
      lease data = block(3);
      data.commit(512);
      const auto r = co_await disk.write_blocks(3, std::move(data), {}, durability);
      if (!r.status)
        how.code = r.status.error();
    } catch (const failure& e) {
      note(how, e);
    }
    co_return how;
  }
  task<ended> flush() {
    ended how;
    try {
      if (const auto r = co_await disk.flush(); !r)
        how.code = r.error();
    } catch (const failure& e) {
      note(how, e);
    }
    co_return how;
  }
};

// Starts a task that nobody waits for, and puts how it ended into `out`.
task<void> keep(task<ended> work, std::optional<ended>& out) { out = co_await std::move(work); }

#define WORKS(call)                                                                                \
  do {                                                                                             \
    const ended how_ = co_await (call);                                                            \
    CHECK_EQ(how_.words, "");                                                                      \
    CHECK(!how_.code);                                                                             \
  } while (false)
#define STARTS(call) CHECK_EQ((call).words, "")

} // namespace

static_assert(io::block_device<bench::disk_type>);
static_assert(exec::tells_deadline<bench::disk_type>);

TEST_CASE("virtio disk: each error has words, a code and a kind") {
  CHECK_EQ(testing::error_text_fault(disk_error::nobody, disk_error::off), "");
  CHECK(virtio::to_errc(disk_error::nobody) == errc::not_connected);
  CHECK(virtio::to_errc(disk_error::no_registers) == errc::unsupported);
  CHECK(virtio::to_errc(disk_error::no_interrupts) == errc::unsupported);
  CHECK(virtio::to_errc(disk_error::no_memory) == errc::no_space);
  CHECK(virtio::to_errc(disk_error::mute) == errc::timed_out);
  CHECK(virtio::to_errc(disk_error::off) == errc::closed);
  CHECK(virtio::to_errc(blk_init_error::reset_timeout) == errc::timed_out);
  CHECK(virtio::to_errc(blk_init_error::no_memory) == errc::no_space);
  CHECK(virtio::to_errc(blk_init_error::config_unstable) == errc::io_failure);
  CHECK(virtio::to_errc(blk_init_error::no_version_1) == errc::unsupported);
  CHECK(virtio::to_errc(blk_init_error::bad_geometry) == errc::unsupported);
}

TEST_CASE("virtio disk: options are valid with a limit up to a day and a block to move") {
  using virtio::disk_options;
  CHECK(disk_options{}.valid());
  CHECK(!disk_options{.time_limit = {}}.valid());
  CHECK(disk_options{.time_limit = time::nanoseconds(1)}.valid());
  CHECK(disk_options{.time_limit = seconds(24 * 3600)}.valid());
  CHECK(!disk_options{.time_limit = seconds(24 * 3600) + time::nanoseconds(1)}.valid());
  CHECK(disk_options{.max_transfer_bytes = 512}.valid());
  CHECK(!disk_options{.max_transfer_bytes = 511}.valid());
}

TEST_CASE("virtio disk: it is found, started, written and read, and gives everything back") {
  CHECK(sizeof(bench::disk_type) < 4096); // USAGE.md, "What it costs"
  CHECK(bench::disk_type::device_type::memory_needed(128) <= 2 * 4096);
  bench on;
  (void)on.pc.add_card();
  on.network_cards = 1;
  CHECK(!virtio::is_disk(on.pc.function(on.pc.place(1))));
  CHECK(virtio::is_card(on.pc.function(on.pc.place(1))));
  on.run([](bench& b) -> task<void> {
    const auto place = b.pc.first(virtio::is_disk);
    REQUIRE(place.has_value());
    CHECK(*place == b.pc.place(0));
    STARTS(b.start(place));
    CHECK(b.disk.running());
    CHECK(b.disk.place() == place);
    CHECK_EQ(b.disk.geometry().block_count, 2048u);
    WORKS(b.write());
    CHECK(b.pc.disk(0).disk[3 * 512] == std::byte{0x5a});
    std::ranges::fill(b.memory, std::byte{0});
    WORKS(b.read(3));
    CHECK(b.memory[3 * 512] == std::byte{0x5a});
    WORKS(b.flush());
    CHECK_EQ(b.pc.disk(0).flushes, 1u);
    b.disk.shutdown();
    b.clean();
    const ended off = co_await b.read();
    CHECK(off.code == errc::closed);
    CHECK(off.kind == thrown::state_conflict);
    CHECK_EQ(off.words, virtio::describe(disk_error::off));
    STARTS(b.start());
    WORKS(b.read());
  }(on));
  CHECK(on.pc.card(1).violations.empty());
}

TEST_CASE("virtio disk: a start that fails says why, holds nothing, and the next one works") {
  struct row {
    const char* what;
    sim_blk_device::options disk;
    blk_init_error why;
    errc code;
    thrown kind;
  };
  const row rows[] = {
      {"does not reset",
       {.never_resets = true},
       blk_init_error::reset_timeout,
       errc::timed_out,
       thrown::io_failure},
      {"is older than virtio 1.0",
       {.features = 0},
       blk_init_error::no_version_1,
       errc::unsupported,
       thrown::invalid_argument},
      {"refuses the features",
       {.reject_features = true},
       blk_init_error::features_rejected,
       errc::unsupported,
       thrown::invalid_argument},
      {"has no queue",
       {.queue_max = 0},
       blk_init_error::queue_unavailable,
       errc::unsupported,
       thrown::invalid_argument},
      {"changes all the time",
       {.config_never_settles = true},
       blk_init_error::config_unstable,
       errc::io_failure,
       thrown::io_failure},
  };
  for (const row& r : rows) {
    bench on({.device = r.disk});
    (void)on.pc.add_disk();
    on.run([](bench& b, const row& wanted) -> task<void> {
      const ended how = b.start();
      if (how.words != virtio::describe(wanted.why))
        std::fprintf(stderr, "  a disk that %s: %s\n", wanted.what, how.words.c_str());
      CHECK_EQ(how.words, virtio::describe(wanted.why));
      CHECK(how.code == wanted.code);
      CHECK(how.kind == wanted.kind);
      b.clean();
      STARTS(b.start(b.pc.place(1)));
      WORKS(b.read());
    }(on, r));
  }
}

TEST_CASE("virtio disk: a start with nobody there, or a disk that cannot do what it is asked") {
  bench on;
  (void)on.pc.add_disk({.interrupts = false});
  (void)on.pc.add_card();
  on.network_cards = 1;
  on.run([](bench& b) -> task<void> {
    constexpr std::size_t silent = 1, card = 2;
    ended how = b.start(std::nullopt);
    CHECK(how.code == errc::not_connected);
    CHECK(how.kind == thrown::io_failure);
    CHECK_EQ(how.words, "this machine has no virtio disk");
    CHECK(!b.disk.place());
    how = b.start(b.pc.place(9)); // an empty slot
    CHECK(how.code == errc::not_connected);
    CHECK(how.kind == thrown::io_failure);
    CHECK_EQ(how.words, pci::describe(pci::open_error::absent));
    how = b.start(b.pc.place(card));
    CHECK(how.code == errc::unsupported);
    CHECK_EQ(how.words, virtio::describe(disk_error::no_registers));
    CHECK_EQ(b.pc.card(card).resets, 0u); // it was left alone
    how = b.start(b.pc.place(silent));
    CHECK(how.code == errc::unsupported);
    CHECK(how.kind == thrown::invalid_argument);
    CHECK_EQ(how.words, virtio::describe(disk_error::no_interrupts));
    b.pc.mappings().refuse_static = true;
    how = b.start();
    CHECK(how.code == errc::no_space);
    CHECK(how.kind == thrown::out_of_space);
    b.clean();
    b.pc.mappings().refuse_static = false;
    b.options.interrupt = {};
    STARTS(b.start(b.pc.place(silent)));
    WORKS(b.read());
  }(on));
}

TEST_CASE("virtio disk: at the limit it is switched off, and all its requests end") {
  bench on;
  on.options.time_limit = seconds(2);
  on.run([](bench& b) -> task<void> {
    STARTS(b.start());
    for (int round = 0; round < 40; ++round) { // more often than it has places
      b.pc.mute(0);
      std::optional<ended> first, second;
      start_detached(keep(b.read(0), first));
      co_await b.sleep(milliseconds(500));
      start_detached(keep(b.read(1), second));
      co_await b.sleep(milliseconds(1490));
      CHECK(!first);
      co_await b.sleep(milliseconds(20));
      REQUIRE(first && second);
      CHECK(first->code == errc::timed_out);
      CHECK(first->kind == thrown::io_failure);
      CHECK_EQ(first->words, virtio::describe(disk_error::mute));
      CHECK(first->took == seconds(2));
      CHECK(second->code == errc::timed_out);
      CHECK(!b.disk.running());
      CHECK(!b.pc.has_bus(0));
      CHECK_EQ(b.pc.mappings().live, 0);
      const ended off = co_await b.read();
      CHECK(off.code == errc::closed);
      b.pc.mute(0, false);
      WORKS(b.find());
      WORKS(b.read());
    }
  }(on));
}

TEST_CASE("virtio disk: a line that never fires makes each request late, and loses none") {
  bench on;
  on.pc.break_line(0);
  on.run([](bench& b) -> task<void> {
    STARTS(b.start());
    for (int i = 0; i < 40; ++i) {
      const ended how = co_await b.read(static_cast<std::size_t>(i));
      CHECK(!how.code);
      CHECK(how.took == seconds(1));
    }
    CHECK_EQ(b.pc.interrupts(0), 0u);
  }(on));
}

TEST_CASE("virtio disk: with an interrupt nothing wakes the program for long but the disk") {
  bench on;
  on.run([](bench& b) -> task<void> {
    STARTS(b.start());
    const ended how = co_await b.read();
    CHECK(!how.code);
    CHECK(how.took == microseconds(100));
    CHECK_EQ(b.pc.interrupts(0), 1u);
    co_await b.sleep(seconds(3));
    // One look at the disk is due after the program ran, and then none.
    CHECK(b.disk.next_deadline() == time::instant::max() ||
          b.disk.next_deadline() <= b.time.now() + seconds(1));
    (void)b.disk.poll();
    CHECK(b.disk.next_deadline() == time::instant::max());
    (void)b.disk.poll();
    CHECK(b.disk.next_deadline() == b.time.now() + seconds(1));
  }(on));
}

TEST_CASE("virtio disk: without an interrupt it is polled while requests are out") {
  bench on;
  on.options.interrupt = {};
  on.run([](bench& b) -> task<void> {
    STARTS(b.start());
    CHECK(b.disk.next_deadline() == time::instant::max());
    const ended how = co_await b.read();
    CHECK(!how.code);
    CHECK(how.took >= microseconds(100));
    CHECK(how.took <= microseconds(120));
    CHECK_EQ(b.pc.interrupts(0), 0u);
    CHECK(b.disk.next_deadline() == time::instant::max());
  }(on));
}

TEST_CASE("virtio disk: two disks share a line, and each takes its own answers") {
  bench on;
  (void)on.pc.add_disk({.latency = microseconds(250)});
  bench::disk_type beside(on.pc, on.time);
  exec::run(
      on.time,
      [](bench& b, bench::disk_type& other) -> task<void> {
        STARTS(b.start());
        other.start(b.pc.place(1), b.options);
        for (int i = 0; i < 40; ++i) {
          std::optional<ended> mine;
          start_detached(keep(b.read(), mine));
          const auto theirs = co_await other.read_blocks(1, 1, b.block(1));
          CHECK(theirs.status.has_value());
          REQUIRE(mine.has_value());
          CHECK(!mine->code);
          CHECK(mine->took == microseconds(100));
        }
        CHECK_EQ(b.pc.interrupts(0), 80u);
      }(on, beside),
      on.world, on.pc, on.disk, beside);
}

TEST_CASE("virtio disk: one that is pulled out ends its requests within a second") {
  bench on;
  on.run([](bench& b) -> task<void> {
    STARTS(b.start());
    for (int round = 0; round < 3; ++round) {
      std::optional<ended> late;
      b.pc.mute(0);
      start_detached(keep(b.read(), late));
      co_await b.sleep(milliseconds(10) + seconds(3) * round); // after some looks, too
      b.pc.pull(0);
      co_await b.sleep(seconds(1));
      REQUIRE(late.has_value());
      CHECK(late->code == errc::io_failure);
      CHECK(late->kind == thrown::io_failure);
      CHECK(!b.disk.running());
      for (int i = 0; i < 3; ++i) {
        const ended gone = co_await b.find();
        CHECK(gone.code == errc::not_connected);
      }
      b.pc.plug(0);
      b.pc.mute(0, false);
      WORKS(b.find());
      WORKS(b.read());
    }
  }(on));
}

TEST_CASE("virtio disk: one that gives up while nobody uses it is noticed by its interrupt") {
  // Long after the last look, and right after it.
  for (const time::duration idle : {seconds(100), milliseconds(1)}) {
    bench on;
    on.run([](bench& b, time::duration quiet) -> task<void> {
      STARTS(b.start());
      WORKS(b.read());
      co_await b.sleep(quiet);
      CHECK(b.disk.running());
      const auto told = b.pc.interrupts(0);
      b.pc.give_up(0);
      CHECK_EQ(b.pc.interrupts(0), told + 1);
      co_await b.sleep(milliseconds(1001));
      CHECK(!b.disk.running());
      CHECK(!b.pc.has_bus(0));
      CHECK_EQ(b.disk.facts().stats().needs_reset, 1u);
      const ended off = co_await b.read();
      CHECK(off.code == errc::closed);
      WORKS(b.find());
      WORKS(b.read());
    }(on, idle));
  }
}

TEST_CASE("virtio disk: a disk that has given up is noticed though the program does not run") {
  // Nothing but the disk's interrupt wakes the loop: the program's own sleep ends much later.
  // Long after the last look, and soon after it, when the next one is not due yet.
  for (const time::duration when : {seconds(10), milliseconds(500)}) {
    bench on;
    on.run([](bench& b, time::duration then) -> task<void> {
      STARTS(b.start());
      WORKS(b.read());
      bool ran_until_then = false, off_a_second_later = false;
      b.world.after(then, [&] {
        ran_until_then = b.disk.running();
        b.pc.give_up(0);
      });
      b.world.after(then + milliseconds(1001), [&] { off_a_second_later = !b.disk.running(); });
      co_await b.sleep(seconds(100));
      CHECK(ran_until_then);
      CHECK(off_a_second_later);
    }(on, when));
  }
}

TEST_CASE("virtio disk: find_medium leaves a disk that runs, and starts one that gave up") {
  bench on;
  on.run([](bench& b) -> task<void> {
    const ended never = co_await b.find();
    CHECK(never.code == errc::not_connected); // no place was named
    STARTS(b.start());
    const unsigned resets = b.pc.disk(0).resets;
    WORKS(b.find());
    CHECK_EQ(b.pc.disk(0).resets, resets);
    b.pc.disk(0).enter_needs_reset(); // and says nothing
    WORKS(b.find());
    WORKS(b.read());
    io::cancel_source stop;
    stop.request_cancel();
    const ended canceled = co_await b.find(stop.token());
    CHECK(canceled.code == errc::canceled);
    b.disk.shutdown();
    WORKS(b.find());
    WORKS(b.read());
  }(on));
}

TEST_CASE("virtio disk: one that does not react is waited for once") {
  bench on({.device = {.never_resets = true}});
  on.run([](bench& b) -> task<void> {
    CHECK(b.start().code == errc::timed_out);
    const unsigned resets = b.pc.disk(0).resets;
    for (int i = 0; i < 3; ++i) {
      const ended again = co_await b.find();
      CHECK(again.code == errc::timed_out);
    }
    CHECK_EQ(b.pc.disk(0).resets, resets);
    CHECK(b.start().code == errc::timed_out); // only start() asks it again
    CHECK(b.pc.disk(0).resets > resets);
  }(on));
}

namespace {

// What was written before the disk ended, and how it ended.
struct loss_row {
  const char* what;
  task<void> (*before)(bench&);
  void (*end)(bench&); // after which a read is late or the disk is off
  bool lost;
};

task<void> written(bench& b) { WORKS(b.write()); }
task<void> written_and_flushed(bench& b) {
  WORKS(b.write());
  WORKS(b.flush());
}
task<void> flushed_then_written(bench& b) {
  WORKS(b.write());
  WORKS(b.flush());
  WORKS(b.write());
}
task<void> written_through(bench& b) { WORKS(b.write(io::block_write::fua)); }
// The flush was sent before the second write was answered, so it does not speak for it.
task<void> written_beside_a_flush(bench& b) {
  WORKS(b.write());
  std::optional<ended> second, flushed;
  start_detached(keep(b.write(), second));
  start_detached(keep(b.flush(), flushed));
  co_await b.sleep(milliseconds(1));
  CHECK(second && !second->code);
  CHECK(flushed && !flushed->code);
}
task<void> flush_refused(bench& b) {
  WORKS(b.write());
  b.pc.disk(0).force_status = virtio::blk_req::ioerr;
  const ended how = co_await b.flush();
  CHECK(how.code == errc::io_failure);
  b.pc.disk(0).force_status = -1;
}
task<void> no_write(bench&) { co_return; }

void mute(bench& b) { b.pc.mute(0); }
void pulled(bench& b) {
  b.pc.mute(0);
  b.pc.pull(0);
}
void gave_up(bench& b) {
  b.pc.mute(0);
  b.pc.give_up(0);
}
void shut_down(bench& b) { b.disk.shutdown(); }

} // namespace

TEST_CASE("virtio disk: a flush fails once after writes that no flush had confirmed") {
  const loss_row rows[] = {
      {"written, mute", written, mute, true},
      {"written, pulled", written, pulled, true},
      {"written, gave up", written, gave_up, true},
      {"written, shut down", written, shut_down, false},
      {"flushed, mute", written_and_flushed, mute, false},
      {"flushed, pulled", written_and_flushed, pulled, false},
      {"flushed then written, mute", flushed_then_written, mute, true},
      {"written through, mute", written_through, mute, false},
      {"written beside a flush, mute", written_beside_a_flush, mute, true},
      {"flush refused, mute", flush_refused, mute, true},
      {"nothing written, mute", no_write, mute, false},
  };
  for (const loss_row& row : rows) {
    bench on;
    on.options.time_limit = seconds(2);
    on.run([](bench& b, const loss_row& wanted) -> task<void> {
      STARTS(b.start());
      auto work = wanted.before(b);
      co_await std::move(work);
      wanted.end(b);
      const ended last = co_await b.read();
      CHECK(last.code.has_value());
      CHECK(!b.disk.running());
      b.pc.mute(0, false);
      b.pc.plug(0);
      WORKS(b.find());
      const ended first = co_await b.flush();
      if (first.code.has_value() != wanted.lost)
        std::fprintf(stderr, "  %s\n", wanted.what);
      CHECK_EQ(first.code.has_value(), wanted.lost);
      if (wanted.lost)
        CHECK(first.code == errc::io_failure);
      WORKS(b.flush()); // it says it once
    }(on, row));
  }
}

TEST_CASE("virtio disk: without a volatile cache nothing is lost") {
  bench on(
      {.device = {.features = sim_blk_device::options{}.features & ~virtio::blk_feature::flush}});
  on.run([](bench& b) -> task<void> {
    STARTS(b.start());
    WORKS(b.write());
    b.pc.pull(0);
    b.pc.plug(0);
    WORKS(b.find());
    WORKS(b.flush());
  }(on));
}

TEST_CASE("virtio disk: a second start goes to another disk, and leaves the first one stopped") {
  bench on;
  (void)on.pc.add_disk({.device = {.capacity_sectors = 4096}});
  on.run([](bench& b) -> task<void> {
    STARTS(b.start());
    b.pc.mute(0);
    std::optional<ended> late;
    start_detached(keep(b.read(), late));
    CHECK(!late);
    STARTS(b.start(b.pc.place(1)));
    co_await b.sleep(microseconds(1));
    REQUIRE(late.has_value());
    CHECK(late->code == errc::closed);
    CHECK(!b.pc.disk(0).driver_ok());
    CHECK(!b.pc.has_bus(0));
    CHECK_EQ(b.disk.geometry().block_count, 4096u);
    CHECK_EQ(b.pc.mappings().live_static, 1);
    WORKS(b.read());
  }(on));
}
