// nvme::drive on a simulated PC: a start against each thing that a drive can do in it, its waits
// while the rest of the program runs, the limit of a request, a drive that is pulled out or reset,
// interrupts that come, are shared or do not come, a flush after each kind of end, and starts and
// requests that are given up half way. After each case the drive has given back all memory and
// mappings, and broke no rule of the model.
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/nvme/drive.hpp>
#include <vtr/nvme/testing/sim_pc.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <cstring>
#include <optional>
#include <string>

using namespace vtr;
using io::testing::thrown;
using nvme::testing::sim_drive_options;

namespace {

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
template <std::size_t Depth = 32>
struct bench {
  using pc_type = nvme::testing::sim_pc<sim::world>;
  using drive_type = nvme::drive<pc_type, exec::executor, Depth>;

  explicit bench(const sim_drive_options& first = {}) { pc.add(first); }
  ~bench() {
    drive.shutdown();
    for (std::size_t n = 0; n < pc.cards().configuration().size(); ++n) {
      for (const char* broken : pc.drive(n).violations)
        std::fprintf(stderr, "  the driver broke a rule: %s\n", broken);
      CHECK(pc.drive(n).violations.empty());
      CHECK_EQ(pc.drive(n).posted_after_stop, 0u);
      CHECK(!pc.drive(n).dma_on);
    }
    CHECK_EQ(pc.mappings().live, 0);
    CHECK_EQ(pc.mappings().live_static, 0);
    CHECK_EQ(pc.mappings().mismatched, 0);
  }
  bench(const bench&) = delete;
  bench& operator=(const bench&) = delete;

  sim::world world{};
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  pc_type pc{world};
  drive_type drive{pc, time};
  nvme::drive_options options{.interrupt = pc.line(0)};
  alignas(4096) std::array<std::byte, 64 * 512> memory{};

  lease block(std::size_t n = 0) {
    return lease::borrow(std::span(memory).subspan((n % 64) * 512, 512));
  }
  lease data(std::byte value) {
    std::ranges::fill(std::span(memory).first(512), value);
    lease filled = block();
    filled.commit(512);
    return filled;
  }
  void run(task<void> work) { exec::run(time, std::move(work), world, pc, drive); }
  task<void> sleep(time::duration t) { co_await io::pause_until(time, time.now() + t, {}); }

  // Runs one call to its end.
  template <class Call>
  task<ended> ends(Call call) {
    ended how;
    const time::instant from = time.now();
    try {
      auto work = call();
      how.code = co_await std::move(work);
    } catch (const failure& e) {
      how.code = e.code();
      how.kind = io::testing::kind_of(e);
      how.words = e.what();
    }
    how.took = time.now() - from;
    co_return how;
  }
  task<std::optional<errc>> starting(std::optional<pci::address> place) {
    auto work = drive.start(place, options);
    co_await std::move(work);
    co_return std::nullopt;
  }
  task<std::optional<errc>> finding(io::cancel_token stop = {}) {
    auto work = drive.find_medium(stop);
    const auto r = co_await std::move(work);
    co_return r ? std::nullopt : std::optional(r.error());
  }
  task<std::optional<errc>> reading(std::size_t n) {
    const auto r = co_await drive.read_blocks(n, 1, block(n));
    co_return r.status ? std::nullopt : std::optional(r.status.error());
  }
  task<std::optional<errc>> writing(io::block_write how) {
    const auto r = co_await drive.write_blocks(3, data(std::byte{0x5a}), {}, how);
    co_return r.status ? std::nullopt : std::optional(r.status.error());
  }
  task<std::optional<errc>> flushing() {
    const auto r = co_await drive.flush();
    co_return r ? std::nullopt : std::optional(r.error());
  }
  task<ended> start() { return start(pc.place(0)); }
  task<ended> start(std::optional<pci::address> place) {
    return ends([this, place] { return starting(place); });
  }
  task<ended> find(io::cancel_token stop = {}) {
    return ends([this, stop] { return finding(stop); });
  }
  task<ended> read(std::size_t n = 0) {
    return ends([this, n] { return reading(n); });
  }
  task<ended> write(io::block_write how = io::block_write::none) {
    return ends([this, how] { return writing(how); });
  }
  task<ended> flush() {
    return ends([this] { return flushing(); });
  }
};

// Starts a task that nobody waits for, and puts how it ended into `out`.
task<void> keep(task<ended> work, std::optional<ended>& out) { out = co_await std::move(work); }

// The rest of the program: it counts tenths of a second until `over`.
task<void> tick(bench<>& b, int& counted, bool& over) {
  while (!over) {
    co_await b.sleep(milliseconds(100));
    ++counted;
  }
}

#define WORKS(call)                                                                                \
  do {                                                                                             \
    const ended how_ = co_await (call);                                                            \
    CHECK_EQ(how_.words, "");                                                                      \
    CHECK(!how_.code);                                                                             \
  } while (false)

} // namespace

TEST_CASE("nvme drive: each error has words, a code and a kind") {
  using nvme::drive_error;
  CHECK_EQ(testing::error_text_fault(drive_error::nobody, drive_error::off), "");
  CHECK(nvme::to_errc(drive_error::nobody) == errc::not_connected);
  CHECK(nvme::to_errc(drive_error::not_ready) == errc::timed_out);
  CHECK(nvme::to_errc(drive_error::no_interrupts) == errc::unsupported);
  CHECK(nvme::to_errc(drive_error::no_memory) == errc::no_space);
  CHECK(nvme::to_errc(drive_error::busy) == errc::no_buffer_space);
  CHECK(nvme::to_errc(drive_error::mute) == errc::timed_out);
  CHECK(nvme::to_errc(drive_error::off) == errc::closed);
  using nvme::init_error;
  CHECK(nvme::to_errc(init_error::absent) == errc::not_connected);
  CHECK(nvme::to_errc(init_error::admin_timeout) == errc::timed_out);
  CHECK(nvme::to_errc(init_error::disable_timeout) == errc::timed_out);
  CHECK(nvme::to_errc(init_error::controller_fatal) == errc::io_failure);
  CHECK(nvme::to_errc(init_error::admin_failed) == errc::io_failure);
  CHECK(nvme::to_errc(init_error::no_memory) == errc::no_space);
  CHECK(nvme::to_errc(init_error::entry_size) == errc::unsupported);
}

TEST_CASE("nvme drive: options are valid with a limit up to a day and a block to move") {
  CHECK(nvme::drive_options{}.valid());
  CHECK(!nvme::drive_options{.time_limit = {}}.valid());
  CHECK(nvme::drive_options{.time_limit = time::nanoseconds(1)}.valid());
  CHECK(nvme::drive_options{.time_limit = seconds(24 * 3600)}.valid());
  CHECK(!nvme::drive_options{.time_limit = seconds(24 * 3600) + time::nanoseconds(1)}.valid());
  CHECK(nvme::drive_options{.max_transfer_bytes = 512}.valid());
  CHECK(!nvme::drive_options{.max_transfer_bytes = 511}.valid());
}

TEST_CASE("nvme drive: it is found, started, written and read, and gives everything back") {
  bench on;
  on.run([](bench<>& b) -> task<void> {
    const auto place = b.pc.first(nvme::is_drive);
    REQUIRE(place.has_value());
    CHECK(*place == b.pc.place(0));
    WORKS(b.start(place));
    CHECK(b.drive.running());
    CHECK_EQ(b.drive.geometry().block_count, 2048u);
    WORKS(b.write());
    CHECK(b.pc.drive(0).media()[3 * 512] == std::byte{0x5a});
    std::ranges::fill(b.memory, std::byte{0});
    WORKS(b.read(3));
    CHECK(b.memory[3 * 512] == std::byte{0x5a});
    WORKS(b.flush());
    CHECK_EQ(b.pc.drive(0).flushes, 1u);
    b.drive.shutdown();
    CHECK(b.pc.drive(0).shutdown_notified);
    CHECK_EQ(b.pc.mappings().live_static, 0);
    const ended off = co_await b.read();
    CHECK(off.code == errc::closed);
    CHECK(off.kind == thrown::state_conflict);
    CHECK_EQ(off.words, nvme::describe(nvme::drive_error::off));
  }(on));
}

TEST_CASE("nvme drive: a drive that needs 20 seconds is waited for while another task runs") {
  bench on({.ready_after = seconds(20), .ready_limit = seconds(25)});
  int ticks = 0;
  on.run([](bench<>& b, int& counted) -> task<void> {
    bool started = false;
    start_detached(tick(b, counted, started));
    const ended how = co_await b.start();
    started = true;
    CHECK(!how.code);
    CHECK(how.took >= seconds(20));
    CHECK(how.took < seconds(20) + milliseconds(20));
    co_await b.sleep(milliseconds(200));
  }(on, ticks));
  CHECK(ticks >= 199);
}

TEST_CASE("nvme drive: a start that fails says why, holds nothing, and the next one works") {
  struct row {
    const char* what;
    sim_drive_options drive{};
    void (*fault)(nvme::testing::sim_options&) = nullptr;
    errc code{};
    thrown kind = thrown::io_failure;
    const char* words = nullptr;
    time::duration least{}, most = milliseconds(20);
  };
  using nvme::describe;
  using nvme::drive_error;
  using nvme::init_error;
  using faults = nvme::testing::sim_options;
  const row rows[] = {
      {.what = "never ready",
       .drive = {.ready_limit = seconds(5)},
       .fault = [](faults& f) { f.never_ready = true; },
       .code = errc::timed_out,
       .words = describe(drive_error::not_ready),
       .least = seconds(5),
       .most = seconds(5) + milliseconds(20)},
      {.what = "broken",
       .fault = [](faults& f) { f.fatal_on_enable = true; },
       .code = errc::io_failure,
       .words = describe(init_error::controller_fatal)},
      {.what = "goes away in a command",
       .fault = [](faults& f) { f.gone_in_admin = true; },
       .code = errc::not_connected,
       .words = describe(init_error::absent)},
      {.what = "refuses a command",
       .fault = [](faults& f) { f.admin_fail_opcode = nvme::admin_op::create_cq; },
       .code = errc::io_failure,
       .words = describe(init_error::admin_failed)},
      {.what = "carries extra bytes",
       .fault = [](faults& f) { f.metadata = 8; },
       .code = errc::unsupported,
       .kind = thrown::invalid_argument,
       .words = describe(init_error::unsupported_format)},
      {.what = "has nothing to store in",
       .fault = [](faults& f) { f.no_active_namespaces = true; },
       .code = errc::unsupported,
       .kind = thrown::invalid_argument,
       .words = describe(init_error::no_namespace)},
  };
  for (const row& r : rows) {
    bench on(r.drive);
    r.fault(on.pc.drive(0).chosen());
    on.run([](bench<>& b, const row& wanted) -> task<void> {
      const ended how = co_await b.start();
      if (how.code != wanted.code || how.words != wanted.words)
        std::fprintf(stderr, "  a drive that %s: %s\n", wanted.what, how.words.c_str());
      CHECK(how.code == wanted.code);
      CHECK(how.kind == wanted.kind);
      CHECK_EQ(how.words, wanted.words);
      CHECK(how.took >= wanted.least);
      CHECK(how.took <= wanted.most);
      CHECK(!b.drive.running());
      CHECK(!b.pc.drive(0).dma_on);
      CHECK_EQ(b.pc.mappings().live_static, 0);
      nvme::testing::sim_options& now = b.pc.drive(0).chosen();
      now.never_ready = now.fatal_on_enable = now.gone_in_admin = now.absent = false;
      now.no_active_namespaces = false;
      now.admin_fail_opcode = -1;
      now.metadata = 0;
      WORKS(b.start());
      WORKS(b.read());
    }(on, r));
  }
}

TEST_CASE("nvme drive: a start with nobody there, or a drive that cannot do what it is asked") {
  bench on;
  (void)on.pc.add({.interrupts = pci::interrupt_kind::none});
  on.run([](bench<>& b) -> task<void> {
    constexpr std::size_t silent = 1;
    ended how = co_await b.start(std::nullopt);
    CHECK(how.code == errc::not_connected);
    CHECK(how.kind == thrown::io_failure);
    CHECK_EQ(how.words, "this machine has no NVMe drive");
    CHECK(!b.drive.place());
    how = co_await b.start(b.pc.place(9)); // an empty slot
    CHECK(how.code == errc::not_connected);
    CHECK(how.kind == thrown::io_failure);
    how = co_await b.start(b.pc.place(silent));
    CHECK(how.code == errc::unsupported);
    CHECK(how.kind == thrown::invalid_argument);
    CHECK_EQ(how.words, nvme::describe(nvme::drive_error::no_interrupts));
    CHECK_EQ(b.pc.drive(silent).admin_commands, 0u);
    b.pc.mappings().refuse_static = true;
    how = co_await b.start();
    CHECK(how.code == errc::no_space);
    CHECK(how.kind == thrown::out_of_space);
    b.pc.mappings().refuse_static = false;
    b.options.interrupt = {};
    WORKS(b.start(b.pc.place(silent)));
    WORKS(b.read());
  }(on));
}

TEST_CASE("nvme drive: one that goes mute at any step of the start costs the limit") {
  for (int step = 0; step < 6; ++step) {
    bench on({.mute_after = step});
    on.options.time_limit = seconds(3);
    on.run([](bench<>& b) -> task<void> {
      const ended how = co_await b.start();
      CHECK(how.code == errc::timed_out);
      CHECK(how.kind == thrown::io_failure);
      CHECK_EQ(how.words, nvme::describe(nvme::init_error::admin_timeout));
      CHECK(how.took >= seconds(3));
      CHECK(how.took < seconds(3) + milliseconds(20));
      CHECK_EQ(b.pc.mappings().live_static, 0);
      CHECK(!b.pc.drive(0).dma_on);
    }(on));
  }
}

TEST_CASE("nvme drive: a step that is mute after a slow one has its whole limit") {
  bench on({.ready_after = seconds(2), .ready_limit = seconds(5), .mute_after = 0});
  on.options.time_limit = seconds(3);
  on.run([](bench<>& b) -> task<void> {
    const ended how = co_await b.start();
    CHECK(how.code == errc::timed_out);
    CHECK(how.took >= seconds(5));
    CHECK(how.took < seconds(5) + milliseconds(20));
  }(on));
}

TEST_CASE("nvme drive: one that is pulled out at any step of the start is not there") {
  for (int step = 0; step < 7; ++step) {
    bench on({.ready_after = milliseconds(1), .mute_after = step});
    on.run([](bench<>& b) -> task<void> {
      std::optional<ended> how;
      start_detached(keep(b.start(), how));
      co_await b.sleep(milliseconds(50)); // it waits for the step that has no answer
      const bool ran = b.drive.running();
      b.pc.pull(0);
      if (ran) {
        const ended found = co_await b.find();
        CHECK(found.code == errc::not_connected);
      }
      co_await b.sleep(milliseconds(5));
      REQUIRE(how.has_value());
      if (!ran)
        CHECK(how->code == errc::not_connected);
      CHECK(!b.drive.running());
      CHECK_EQ(b.pc.mappings().live_static, 0);
    }(on));
  }
}

TEST_CASE("nvme drive: at the limit it is switched off, and all its requests end") {
  bench<4> on;
  on.options.time_limit = seconds(2);
  on.run([](bench<4>& b) -> task<void> {
    WORKS(b.start());
    // More often than it has places, and it starts again each time.
    for (int round = 0; round < 6; ++round) {
      b.pc.drive(0).stall = true;
      std::array<std::optional<ended>, 4> late;
      start_detached(keep(b.read(0), late[0]));
      co_await b.sleep(milliseconds(500));
      for (std::size_t n = 1; n < 4; ++n)
        start_detached(keep(b.read(n), late[n]));
      const ended full = co_await b.read(5); // four places
      CHECK(full.code == errc::no_buffer_space);
      co_await b.sleep(milliseconds(1490));
      CHECK(!late[0]);
      co_await b.sleep(milliseconds(20));
      for (const auto& each : late) {
        REQUIRE(each.has_value());
        CHECK(each->code == errc::timed_out);
        CHECK(each->kind == thrown::io_failure);
        CHECK_EQ(each->words, nvme::describe(nvme::drive_error::mute));
      }
      CHECK(late[0]->took == seconds(2)); // from its own submission
      CHECK(!b.drive.running());
      CHECK(!b.pc.drive(0).dma_on);
      CHECK_EQ(b.pc.mappings().live, 0);
      CHECK_EQ(b.pc.mappings().live_static, 0);
      const ended off = co_await b.read();
      CHECK(off.code == errc::closed);
      b.pc.drive(0).stall = false;
      WORKS(b.find());
      for (std::size_t n = 0; n < 4; ++n)
        WORKS(b.read(n));
    }
  }(on));
}

TEST_CASE("nvme drive: requests that are answered in time move the limit") {
  bench on;
  on.options.time_limit = milliseconds(300);
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    for (int i = 0; i < 20; ++i) {
      WORKS(b.read());
      co_await b.sleep(milliseconds(100));
    }
    // One that is late, behind others that are not.
    b.pc.drive(0).chosen().answers = 0;
    std::optional<ended> late;
    start_detached(keep(b.read(1), late));
    co_await b.sleep(milliseconds(100));
    b.pc.drive(0).chosen().answers = -1;
    WORKS(b.read(2));
    co_await b.sleep(milliseconds(250));
    REQUIRE(late.has_value());
    CHECK(late->code == errc::timed_out);
    CHECK(late->took == milliseconds(300));
  }(on));
}

TEST_CASE("nvme drive: a line that never fires makes each request late, and loses none") {
  bench on;
  on.pc.break_line(0);
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    for (int i = 0; i < 40; ++i) {
      const ended how = co_await b.read(static_cast<std::size_t>(i));
      CHECK(!how.code);
      CHECK(how.took == nvme::status_period);
    }
    // At a limit below a second, what has arrived is taken first.
    b.drive.shutdown();
    b.options.time_limit = milliseconds(200);
    WORKS(b.start());
    const ended how = co_await b.read();
    CHECK(!how.code);
    CHECK(how.took == milliseconds(200));
    CHECK_EQ(b.pc.interrupts(0), 0u);
  }(on));
}

TEST_CASE("nvme drive: an interrupt that was lost once costs a second once") {
  bench on;
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    b.pc.break_line(0);
    std::optional<ended> lost;
    start_detached(keep(b.read(), lost));
    co_await b.sleep(milliseconds(1));
    b.pc.break_line(0, false);
    co_await b.sleep(milliseconds(1100));
    REQUIRE(lost.has_value());
    CHECK(!lost->code);
    const ended next = co_await b.read();
    CHECK(!next.code);
    CHECK(next.took == time::microseconds(100));
  }(on));
}

TEST_CASE("nvme drive: with an interrupt nothing wakes the program but the drive") {
  bench on;
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    CHECK(b.drive.next_deadline() == time::instant::max());
    std::optional<ended> read;
    start_detached(keep(b.read(), read));
    CHECK(b.drive.next_deadline() == b.time.now() + nvme::status_period);
    co_await b.sleep(milliseconds(1));
    REQUIRE(read.has_value());
    CHECK(read->took == time::microseconds(100));
    CHECK_EQ(b.pc.interrupts(0), 1u);
    CHECK(b.drive.next_deadline() == time::instant::max());
  }(on));
}

TEST_CASE("nvme drive: without an interrupt it is polled while requests are out") {
  bench on;
  on.options.interrupt = {};
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    CHECK(b.drive.next_deadline() == time::instant::max());
    const ended how = co_await b.read();
    CHECK(!how.code);
    CHECK(how.took >= time::microseconds(100));
    CHECK(how.took <= time::microseconds(120));
    CHECK_EQ(b.pc.interrupts(0), 0u);
  }(on));
}

TEST_CASE("nvme drive: two drives share a line, and each takes its own answers") {
  bench on;
  (void)on.pc.add({.latency = time::microseconds(250)});
  bench<>::drive_type beside(on.pc, on.time);
  exec::run(
      on.time,
      [](bench<>& b, bench<>::drive_type& other) -> task<void> {
        WORKS(b.start());
        auto start = other.start(b.pc.place(1), b.options);
        co_await std::move(start);
        for (int i = 0; i < 40; ++i) {
          std::optional<ended> mine;
          start_detached(keep(b.read(), mine));
          const auto theirs = co_await other.read_blocks(1, 1, b.block(1));
          CHECK(theirs.status.has_value());
          REQUIRE(mine.has_value());
          CHECK(!mine->code);
          CHECK(mine->took == time::microseconds(100));
        }
        CHECK_EQ(b.pc.interrupts(0), 80u);
        // One goes mute: the other one works on.
        b.pc.drive(1).stall = true;
        bool timed_out = false;
        try {
          (void)co_await other.read_blocks(1, 1, b.block(1));
        } catch (const io_failure& e) {
          timed_out = e.is(nvme::drive_error::mute);
        }
        CHECK(timed_out);
        WORKS(b.read());
      }(on, beside),
      on.world, on.pc, on.drive, beside);
}

TEST_CASE("nvme drive: with one MSI message no answer is left behind") {
  bench on({.interrupts = pci::interrupt_kind::msi});
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    for (int round = 0; round < 20; ++round) {
      std::array<std::optional<ended>, 3> each;
      for (std::size_t n = 0; n < 3; ++n)
        start_detached(keep(b.read(n), each[n])); // answered at one time: the first one tells
      co_await b.sleep(milliseconds(1));
      for (const auto& one : each) {
        REQUIRE(one.has_value());
        CHECK(!one->code);
        CHECK(one->took == time::microseconds(100));
      }
    }
  }(on));
}

TEST_CASE("nvme drive: one that is pulled out ends its requests within a second") {
  bench on;
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    for (int round = 0; round < 3; ++round) {
      std::optional<ended> late;
      b.pc.drive(0).stall = true;
      start_detached(keep(b.read(), late));
      co_await b.sleep(milliseconds(10) + seconds(3) * round); // after some looks, too
      b.pc.pull(0);
      co_await b.sleep(seconds(1));
      REQUIRE(late.has_value());
      CHECK(late->code == errc::io_failure);
      CHECK(late->kind == thrown::io_failure);
      CHECK(!b.drive.running());
      // It is asked each time, and is not there each time.
      for (int i = 0; i < 3; ++i) {
        const ended gone = co_await b.find();
        CHECK(gone.code == errc::not_connected);
        CHECK(gone.took == time::duration{});
      }
      b.pc.plug(0);
      b.pc.drive(0).stall = false;
      WORKS(b.find());
      WORKS(b.read());
    }
  }(on));
}

TEST_CASE("nvme drive: one that was reset or broke ends its requests, and starts again") {
  for (const bool fatal : {false, true}) {
    bench on;
    on.run([](bench<>& b, bool broke) -> task<void> {
      WORKS(b.start());
      b.pc.drive(0).stall = true;
      std::optional<ended> late;
      start_detached(keep(b.read(), late));
      co_await b.sleep(milliseconds(10));
      if (broke)
        b.pc.drive(0).set_fatal();
      else
        b.pc.reset(0);
      co_await b.sleep(seconds(1));
      REQUIRE(late.has_value());
      CHECK(late->code == errc::io_failure);
      b.pc.drive(0).stall = false;
      WORKS(b.find());
      WORKS(b.read());
      // While no request is out nobody looks at it, but find_medium() does.
      if (broke)
        b.pc.drive(0).set_fatal();
      else
        b.pc.reset(0);
      WORKS(b.find());
      const ended after = co_await b.read();
      CHECK(!after.code);
      CHECK(after.took == time::microseconds(100));
    }(on, fatal));
  }
}

TEST_CASE("nvme drive: find_medium does nothing to a drive that runs") {
  bench on;
  on.run([](bench<>& b) -> task<void> {
    const ended never = co_await b.find();
    CHECK(never.code == errc::not_connected); // no place was named
    WORKS(b.start());
    const unsigned commands = b.pc.drive(0).admin_commands;
    WORKS(b.find());
    CHECK_EQ(b.pc.drive(0).admin_commands, commands);
    b.drive.shutdown();
    WORKS(b.find());
    CHECK_EQ(b.pc.drive(0).admin_commands, 2 * commands);
    WORKS(b.read());
  }(on));
}

TEST_CASE("nvme drive: a mute drive is waited for once") {
  bench on({.ready_limit = seconds(7)});
  on.options.time_limit = seconds(2);
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    b.pc.drive(0).stall = true;
    b.pc.drive(0).chosen().never_ready = true;
    const ended mute = co_await b.read();
    CHECK(mute.code == errc::timed_out);
    const ended first = co_await b.find();
    CHECK(first.code == errc::timed_out);
    CHECK(first.took >= seconds(7));
    for (int i = 0; i < 40; ++i) {
      const ended again = co_await b.find();
      CHECK(again.code == errc::timed_out);
      CHECK(again.took == time::duration{});
    }
    // Only start() asks it again.
    b.pc.drive(0).stall = false;
    b.pc.drive(0).chosen().never_ready = false;
    const ended still = co_await b.find();
    CHECK(still.code == errc::timed_out);
    WORKS(b.start());
    WORKS(b.read());
    b.drive.shutdown();
    WORKS(b.find());
  }(on));
}

namespace {

// What was written before the drive ended, and how it ended.
struct loss_row {
  const char* what;
  task<void> (*before)(bench<>&);
  void (*end)(bench<>&); // after which a read is late or the drive is off
  bool lost;
};

task<void> written(bench<>& b) { WORKS(b.write()); }
task<void> written_and_flushed(bench<>& b) {
  WORKS(b.write());
  WORKS(b.flush());
}
task<void> flushed_then_written(bench<>& b) {
  WORKS(b.write());
  WORKS(b.flush());
  WORKS(b.write());
}
task<void> written_through(bench<>& b) { WORKS(b.write(io::block_write::fua)); }
// The flush was sent before the second write was answered, so it does not speak for it.
task<void> written_beside_a_flush(bench<>& b) {
  WORKS(b.write());
  std::optional<ended> second, flushed;
  start_detached(keep(b.write(), second));
  start_detached(keep(b.flush(), flushed));
  co_await b.sleep(milliseconds(1));
  CHECK(second && !second->code);
  CHECK(flushed && !flushed->code);
}
task<void> flush_refused(bench<>& b) {
  WORKS(b.write());
  b.pc.drive(0).force_status = 0x06; // Internal Error
  const ended how = co_await b.flush();
  CHECK(how.code == errc::io_failure);
  b.pc.drive(0).force_status = -1;
}
task<void> nothing(bench<>&) { co_return; }

void mute(bench<>& b) { b.pc.drive(0).stall = true; }
void pulled(bench<>& b) { b.pc.pull(0); }
void reset(bench<>& b) { b.pc.reset(0); }
void broken(bench<>& b) {
  b.pc.drive(0).stall = true;
  b.pc.drive(0).set_fatal();
}
void shut_down(bench<>& b) { b.drive.shutdown(); }

} // namespace

TEST_CASE("nvme drive: a flush fails once after writes that no flush had confirmed") {
  const loss_row rows[] = {
      {"written, mute", written, mute, true},
      {"written, pulled", written, pulled, true},
      {"written, reset", written, reset, true},
      {"written, broken", written, broken, true},
      {"written, shut down", written, shut_down, false},
      {"flushed, mute", written_and_flushed, mute, false},
      {"flushed, pulled", written_and_flushed, pulled, false},
      {"flushed then written, mute", flushed_then_written, mute, true},
      {"written through, mute", written_through, mute, false},
      {"written beside a flush, mute", written_beside_a_flush, mute, true},
      {"flush refused, mute", flush_refused, mute, true},
      {"nothing written, mute", nothing, mute, false},
  };
  for (const loss_row& row : rows) {
    bench on;
    on.options.time_limit = seconds(2);
    on.run([](bench<>& b, const loss_row& wanted) -> task<void> {
      WORKS(b.start());
      auto work = wanted.before(b);
      co_await std::move(work);
      wanted.end(b);
      const ended last = co_await b.read();
      CHECK(last.code.has_value());
      CHECK(!b.drive.running());
      b.pc.drive(0).stall = false;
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

TEST_CASE("nvme drive: a loss is told although another start came between") {
  bench on;
  (void)on.pc.add();
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    WORKS(b.write());
    b.pc.pull(0);
    const ended gone = co_await b.find();
    CHECK(gone.code == errc::not_connected);
    WORKS(b.start(b.pc.place(1)));
    const ended told = co_await b.flush();
    CHECK(told.code == errc::io_failure);
    WORKS(b.flush());
    // The same after a shutdown that wrote back all that it had.
    WORKS(b.write());
    b.pc.pull(1);
    const ended second = co_await b.find();
    CHECK(second.code == errc::not_connected);
    b.pc.plug(1);
    WORKS(b.find());
    b.drive.shutdown();
    WORKS(b.find());
    const ended still = co_await b.flush();
    CHECK(still.code == errc::io_failure);
    WORKS(b.flush());
  }(on));
}

TEST_CASE("nvme drive: a drive that did not disable may not use memory before it has") {
  bench on;
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    b.pc.drive(0).chosen().never_disable = true;
    b.drive.shutdown();
    CHECK(!b.pc.drive(0).dma_on);
    std::optional<ended> how;
    start_detached(keep(b.start(), how));
    bool used = false;
    while (!how) {
      used = used || b.pc.drive(0).dma_on;
      co_await b.sleep(milliseconds(10));
    }
    CHECK(how->code == errc::timed_out);
    CHECK(!used);
    b.pc.drive(0).chosen().never_disable = false;
    b.pc.reset(0);
    WORKS(b.start());
    WORKS(b.read());
  }(on));
}

TEST_CASE("nvme drive: without a volatile cache nothing is lost") {
  bench on({.volatile_cache = false});
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    WORKS(b.write());
    b.pc.pull(0);
    b.pc.plug(0);
    WORKS(b.find());
    WORKS(b.flush());
  }(on));
}

TEST_CASE("nvme drive: shutdown ends the requests, and a start that runs") {
  bench on({.ready_after = seconds(5), .ready_limit = seconds(10)});
  on.run([](bench<>& b) -> task<void> {
    std::optional<ended> start, second, find;
    start_detached(keep(b.start(), start));
    co_await b.sleep(seconds(1));
    start_detached(keep(b.start(), second)); // the first one goes on
    REQUIRE(second.has_value());
    CHECK(second->code == errc::no_buffer_space);
    CHECK(second->kind == thrown::state_conflict);
    start_detached(keep(b.find(), find));
    REQUIRE(find.has_value());
    CHECK(find->code == errc::no_buffer_space);
    CHECK(!start);
    b.drive.shutdown();
    CHECK_EQ(b.pc.mappings().live_static, 0);
    co_await b.sleep(milliseconds(2));
    REQUIRE(start.has_value());
    CHECK(start->code == errc::closed);
    CHECK(start->kind == thrown::state_conflict);

    WORKS(b.start());
    b.pc.drive(0).stall = true;
    std::optional<ended> late;
    start_detached(keep(b.read(), late));
    CHECK(!late);
    b.drive.shutdown();
    REQUIRE(late.has_value());
    CHECK(late->code == errc::closed);
    CHECK(late->took == time::duration{});
  }(on));
}

TEST_CASE("nvme drive: a start whose task is destroyed leaves nothing behind") {
  bench on({.ready_after = seconds(5), .ready_limit = seconds(10)});
  on.run([](bench<>& b) -> task<void> {
    {
      auto start = b.drive.start(b.pc.place(0), b.options);
      start.handle().resume();
      CHECK(!start.done());
      CHECK_EQ(b.pc.mappings().live_static, 1);
    }
    CHECK_EQ(b.pc.mappings().live_static, 0);
    CHECK(!b.pc.drive(0).dma_on);
    WORKS(b.start());
    WORKS(b.read());
  }(on));
}

TEST_CASE("nvme drive: find_medium ends when it is told to stop") {
  bench on({.ready_limit = seconds(10)});
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    b.drive.shutdown();
    b.pc.drive(0).chosen().never_ready = true;
    io::cancel_source stop;
    std::optional<ended> find;
    start_detached(keep(b.find(stop.token()), find));
    co_await b.sleep(seconds(1));
    CHECK(!find);
    stop.request_cancel();
    co_await b.sleep(milliseconds(2));
    REQUIRE(find.has_value());
    CHECK(find->code == errc::canceled);
    CHECK_EQ(b.pc.mappings().live_static, 0);
    // That is no verdict on the drive: it is asked again.
    b.pc.drive(0).chosen().never_ready = false;
    WORKS(b.find());
  }(on));
}

TEST_CASE("nvme drive: a second start goes to another drive, and leaves the first one stopped") {
  bench on;
  (void)on.pc.add({.blocks = 4096});
  on.run([](bench<>& b) -> task<void> {
    WORKS(b.start());
    WORKS(b.start(b.pc.place(1)));
    CHECK(b.pc.drive(0).shutdown_notified);
    CHECK(!b.pc.drive(0).dma_on);
    CHECK_EQ(b.drive.geometry().block_count, 4096u);
    CHECK_EQ(b.pc.mappings().live_static, 1);
    WORKS(b.read());
  }(on));
}
