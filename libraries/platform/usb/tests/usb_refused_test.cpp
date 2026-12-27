// What a coroutine frame that is refused does to the drivers whose rare steps take frames of
// their own: msc::disk, hub_watcher and the CDC supervisor. Each case is run again and again
// with the default pool emptied one turn of the loop later, so that every frame taken on the
// way is refused once; afterwards the driver has to work as before. Also how many frames a
// transfer takes.
#include <array>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/hub_path.hpp>
#include <vtr/usb/hub_watch.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/recovery.hpp>
#include <vtr/usb/testing/next_port.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/storage_rig.hpp>

using namespace vtr;
using namespace vtr::usb;
using io::testing::thrown;
using usb::testing::sim_host;
using usb::testing::status_fault;

namespace {

constexpr int never = 1 << 30;

// A simulated bus whose run() empties the default pool at its turn `empty_at`, for `empty_for`.
struct bed {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  sim_host hc;
  int empty_at = never;
  time::duration empty_for = time::seconds(1000);
  int turns = 0; // of the last run()
  std::optional<refused_frames::emptied_pool> empty;

  bed() = default;
  ~bed() { hc.shutdown(); }
  sim_host& host() { return hc; }
  void plug(usb::testing::function& f) { hc.attach(&f); }
  void unplug() { hc.detach(); }
  task<io::result<speed>> reset_port() { return reset_root_port(hc, ex, {}); }

  // False if `t` does not end, or spins. `disturb` is called at turn `at`.
  bool run(task<void> t, int at = never, const std::function<void()>& disturb = {}) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = world.now() + time::seconds(200);
    time::instant refill = time::instant::max();
    for (turns = 0; !hook.done; ++turns) {
      if (turns == 200'000)
        return false;
      if (turns == at)
        disturb();
      if (turns == empty_at) {
        empty.emplace();
        refill = world.now() + empty_for;
      }
      if (world.now() >= refill)
        empty.reset();
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(32) > 0;
      progress |= hc.poll();
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max() || next > end)
        return false;
      world.wait(next);
    }
    empty.reset();
    empty_at = never;
    return true;
  }
};

// --- the stick ----------------------------------------------------------------------------------

// A stick whose medium stays in it: a request that owes a recovery does it first, and goes on.
struct rig : usb::testing::storage_rig<bed> {
  rig() : storage_rig({.removable = false}) {}
};

enum class what : std::uint8_t { start, read, write, flush };
struct ended {
  thrown kind = thrown::none;
  std::uint64_t frames = 0; // the operation took
};

// `work`, awaited in the pool as it is, or already emptied (`now`: once the operation has its
// first frame).
template <class Op>
task<void> settle(rig& f, bool now, Op work, ended& out) {
  if (now)
    f.empty.emplace();
  try {
    (void)co_await std::move(work);
  } catch (const vtr::failure& e) {
    out.kind = io::testing::kind_of(e);
  }
}
lease block_of(rig& f, std::uint8_t value) {
  lease data = f.buffer();
  std::memset(data.append(512).data(), value, 512);
  return data;
}
task<void> work_on(rig& f, what op, bool now, ended& out) {
  const auto before = refused_frames::frames_given();
  if (op == what::start)
    co_await settle(
        f, now, f.drive.start(f.function, *msc::find_storage(f.stick.configurations[0]), {}), out);
  else if (op == what::read)
    co_await settle(f, now, f.drive.read_blocks(3, 1, f.buffer()), out);
  else if (op == what::write)
    co_await settle(f, now, f.drive.write_blocks(3, block_of(f, 0x5a), {}, io::block_write::fua),
                    out);
  else
    co_await settle(f, now, f.drive.flush(), out);
  out.frames = refused_frames::frames_given() - before;
}

// `op` on a started stick that `prepare` has set up, with its frames refused from each turn on.
// Whatever ends, the next request works, once the disk is started and has its medium. How many
// ended for the want of a frame.
int refused_at_each_turn(what op, void (*prepare)(rig&)) {
  int refused = 0;
  for (int at = -1; at < 1000; ++at) {
    rig f;
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(3, 1, 0x5a).ok());
    prepare(f);
    if (at >= 0)
      f.empty_at = at;
    const auto failed_before = f.drive.stats().failed;
    ended r;
    REQUIRE(f.run(work_on(f, op, at < 0, r)));
    const bool reached = f.turns > at;
    CHECK_EQ(f.buffers_free(), usb::testing::storage_buffers::count);
    if (r.kind == thrown::out_of_space) {
      ++refused;
      if (op == what::start)
        // Attached only with what the stick said of itself.
        CHECK(!f.drive.ready() && f.drive.attached() == (f.drive.info().id.vendor[0] != '\0'));
      else if (f.drive.stats().failed != failed_before)
        CHECK(!f.drive.ready()); // why the command failed was not learned: another medium?
    }
    f.stick.failures.clear();
    f.stick.status_faults.clear();
    if (!f.drive.attached())
      REQUIRE(f.start().has_value());
    if (!f.drive.ready())
      REQUIRE(f.find_medium().has_value());
    CHECK(f.reads_as(3, 0x5a));
    CHECK_EQ(f.stick.invalid, 0u);
    if (!reached)
      return refused;
  }
  CHECK(false); // it never ended before the pool was emptied
  return refused;
}
void as_it_is(rig&) {}
void owes_a_recovery(rig& f) {
  f.stick.status_faults = {status_fault::signature};
  CHECK(!f.read(3).ok());
}
void stalls_its_data(rig& f) { f.stick.failures = {{scsi::sense_key::medium_error, 0x11, 0}}; }
void changes_its_medium(rig& f) {
  f.stick.failures = {{scsi::sense_key::unit_attention, scsi::code_medium_changed, 0}};
}

TEST_CASE("usb refused: a stick's transfer takes one frame where the compiler elides") {
  rig f;
  REQUIRE(f.start().has_value());
  for (const what op : {what::read, what::write, what::flush}) {
    ended r;
    REQUIRE(f.run(work_on(f, op, false, r)));
    CHECK(r.kind == thrown::none);
    // The operation's own, and settle()'s where that one is not elided.
    if (vtr::testing::elides_awaited_frames)
      CHECK_EQ(r.frames, 1u);
    else
      CHECK(r.frames > 1u);
  }
}

TEST_CASE("usb refused: a stick whose start is refused a frame is detached, or finds no medium") {
  CHECK(refused_at_each_turn(what::start, as_it_is) > 0);
}

TEST_CASE("usb refused: a stick's request that is refused a frame leaves the disk usable") {
  for (const what op : {what::read, what::write, what::flush}) {
    const int refused = refused_at_each_turn(op, as_it_is);
    CHECK_EQ(refused == 0, vtr::testing::elides_awaited_frames);
    CHECK(refused_at_each_turn(op, owes_a_recovery) > 0);
    (void)refused_at_each_turn(op, changes_its_medium);
  }
  CHECK(refused_at_each_turn(what::read, stalls_its_data) > 0);
  CHECK(refused_at_each_turn(what::write, stalls_its_data) > 0);
}

// --- a hub's ports ------------------------------------------------------------------------------

using pool_type = fixed_buffer_pool<2048, 32>;
using hub = hub_device<sim_host, exec::executor, pool_type>;

// A device it was given is there until it is told that it went, and it is told each once.
struct one_device {
  hub* driver;
  pool_type* pool;
  device found{};
  bool there = false;
  bool refuses_a_loss = false; // the next disconnected() has no frame for what it does
  task<bool> connected(std::uint8_t port, io::cancel_token stop) {
    CHECK(!there);
    lease scratch = pool->try_acquire();
    const auto r = co_await driver->enumerate_port(port, 9, scratch, found, stop);
    there = r.has_value();
    co_return there;
  }
  task<void> disconnected(std::uint8_t) {
    CHECK(there);
    if (std::exchange(refuses_a_loss, false))
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
    there = false;
    co_return;
  }
};

struct hub_bed : bed {
  pool_type pool;
  usb::testing::hub_model model{4};
  usb::testing::ecm_model fn;
  device on;
  hub driver{hc, ex, pool};
  one_device sink{&driver, &pool};
  hub_watcher<hub, one_device> watch{driver, sink};
  io::cancel_source stop;
  io::error end{};

  static task<void> start(hub_bed& x, io::result<void>& out) {
    const auto s = co_await x.reset_port();
    lease scratch = x.pool.try_acquire();
    out = co_await enumerate(x.hc, x.ex, *s, 1, scratch, x.on, {});
    if (out)
      out = co_await x.driver.start(x.on, {});
  }
  static task<void> watching(hub_bed& x) { x.end = co_await x.watch.run(x.stop.token()); }
  static task<void> script(hub_bed& x) {
    co_await x.ex.sleep_for(time::seconds(8));
    CHECK(x.sink.there);
    CHECK_EQ(x.watch.taken(), 1u << 2);
    x.model.unplug(2);
    co_await x.ex.sleep_for(time::seconds(8));
    CHECK(!x.sink.there);
    CHECK_EQ(x.watch.taken(), 0u);
    x.stop.request_cancel();
  }
  static task<void> both(hub_bed& x) { co_await when_all(watching(x), script(x)); }
};

TEST_CASE("usb refused: a hub watcher refused a frame tells of each device all the same") {
  std::uint64_t refused = 0;
  int at = 0;
  for (bool reached = true; reached; ++at) {
    hub_bed x;
    x.hc.attach(&x.model);
    x.model.plug(2, &x.fn);
    io::result<void> up{};
    REQUIRE(x.run(hub_bed::start(x, up)));
    REQUIRE(up.has_value());
    x.empty_at = at;
    x.empty_for = time::seconds(3);
    REQUIRE(x.run(hub_bed::both(x)));
    reached = x.turns > at;
    CHECK(x.end == io::error::canceled);
    CHECK_EQ(x.watch.stats().connects, 1u);
    CHECK_EQ(x.watch.stats().disconnects, 1u);
    CHECK_EQ(x.pool.available(), x.pool.count());
    refused += x.watch.stats().no_memory;
    // A wait after each pass, 13 in 3 s of 250 ms, over the hub and its four ports.
    CHECK(x.watch.stats().no_memory <= 13u * 5u);
  }
  CHECK(at > 10);
  CHECK(refused > 0);
}

TEST_CASE("usb refused: a sink that is refused a frame is told of the loss again") {
  hub_bed x;
  x.hc.attach(&x.model);
  x.model.plug(2, &x.fn);
  io::result<void> up{};
  REQUIRE(x.run(hub_bed::start(x, up)));
  REQUIRE(up.has_value());
  x.sink.refuses_a_loss = true;
  REQUIRE(x.run(hub_bed::both(x)));
  CHECK(!x.sink.refuses_a_loss);
  CHECK(x.end == io::error::canceled);
  CHECK_EQ(x.watch.stats().no_memory, 1u);
  CHECK_EQ(x.watch.stats().disconnects, 1u);
}

// Takes the device of any port. The first `refusals` losses it is told of have no frame.
struct several_devices {
  hub* driver;
  pool_type* pool;
  int refusals = 0;
  std::array<device, 5> found{};
  std::uint16_t there = 0;
  std::uint8_t starved = 0; // the port whose device has no frame
  task<bool> connected(std::uint8_t port, io::cancel_token stop) {
    if (port == starved)
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
    lease scratch = pool->try_acquire();
    const auto r = co_await driver->enumerate_port(port, static_cast<std::uint8_t>(port + 1),
                                                   scratch, found[port], stop);
    if (r)
      there |= static_cast<std::uint16_t>(1u << port);
    co_return r.has_value();
  }
  task<void> disconnected(std::uint8_t port) {
    CHECK((there >> port & 1) != 0); // told once
    if (refusals != 0) {
      --refusals;
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
    }
    there &= static_cast<std::uint16_t>(~(1u << port));
    co_return;
  }
};

// Two devices behind a hub that is pulled out, and a stop 5 s later.
struct lost_hub {
  hub_bed base;
  usb::testing::ecm_model second;
  several_devices sink{&base.driver, &base.pool};
  hub_watcher<hub, several_devices> watch{base.driver, sink};
  bool ended = false;

  static task<void> watching(lost_hub& f) {
    f.base.end = co_await f.watch.run(f.base.stop.token());
    f.ended = true;
  }
  static task<void> leaves(lost_hub& f, bool& ended_unstopped) {
    co_await f.base.ex.sleep_for(time::seconds(2));
    CHECK_EQ(f.sink.there, 1u << 1 | 1u << 3);
    f.base.hc.detach();
    co_await f.base.ex.sleep_for(time::seconds(5));
    ended_unstopped = f.ended;
    f.base.stop.request_cancel();
  }
  static task<void> both(lost_hub& f, bool& ended_unstopped) {
    co_await when_all(watching(f), leaves(f, ended_unstopped));
  }
  // Whether run() ended before it was stopped.
  bool run() {
    base.hc.attach(&base.model);
    base.model.plug(1, &base.fn);
    base.model.plug(3, &second);
    io::result<void> up{};
    REQUIRE(base.run(hub_bed::start(base, up)));
    REQUIRE(up.has_value());
    bool ended_unstopped = false;
    REQUIRE(base.run(both(*this, ended_unstopped)));
    CHECK(base.end == io::error::not_connected);
    return ended_unstopped;
  }
};

TEST_CASE("usb refused: every device of a lost hub is told gone, a refused one again") {
  lost_hub f;
  f.sink.refusals = 3; // both ports, and the first once more
  CHECK(f.run());
  CHECK_EQ(f.sink.there, 0u);
  CHECK_EQ(f.watch.taken(), 0u);
  CHECK_EQ(f.watch.stats().disconnects, 2u);
  CHECK_EQ(f.watch.stats().no_memory, 3u);
}

TEST_CASE("usb refused: a stopped watch says which devices of a lost hub were not told gone") {
  lost_hub f;
  f.sink.refusals = never;
  CHECK(!f.run());
  CHECK_EQ(f.watch.taken(), 1u << 1 | 1u << 3);
  CHECK_EQ(f.watch.stats().disconnects, 0u);
  CHECK(f.watch.stats().no_memory <= 44u); // two each 250 ms for 5 s, and the last pass
}

task<void> starves_and_eats(lost_hub& f) {
  co_await f.base.ex.sleep_for(time::seconds(2));
  CHECK_EQ(f.sink.there, 1u << 3);
  CHECK(f.watch.stats().no_memory >= 2u); // it was asked again meanwhile
  f.sink.starved = 0;
  co_await f.base.ex.sleep_for(time::seconds(1));
  CHECK_EQ(f.sink.there, 1u << 1 | 1u << 3);
  f.base.stop.request_cancel();
}

TEST_CASE("usb refused: a device without a frame holds up no other port of its hub") {
  lost_hub f;
  f.base.hc.attach(&f.base.model);
  f.base.model.plug(1, &f.base.fn);
  f.base.model.plug(3, &f.second);
  io::result<void> up{};
  REQUIRE(f.base.run(hub_bed::start(f.base, up)));
  REQUIRE(up.has_value());
  f.sink.starved = 1;
  const auto both = [](lost_hub& of) -> task<void> {
    co_await when_all(lost_hub::watching(of), starves_and_eats(of));
  };
  REQUIRE(f.base.run(both(f)));
  CHECK(f.ended);
}

task<void> enumerate_on(hub_bed& x, std::uint8_t port, device& into, ended& out) {
  lease scratch = x.pool.try_acquire();
  try {
    if (!co_await x.driver.enumerate_port(port, static_cast<std::uint8_t>(port + 1), scratch, into,
                                          {}))
      out.kind = thrown::io_failure;
  } catch (const vtr::failure& e) {
    out.kind = io::testing::kind_of(e);
  }
}

TEST_CASE("usb refused: a device whose enumeration broke off does not answer for the next one") {
  int refused = 0, at = 0;
  for (bool reached = true; reached; ++at) {
    hub_bed x;
    usb::testing::ecm_model second;
    x.hc.attach(&x.model);
    x.model.plug(2, &x.fn);
    x.model.plug(3, &second);
    io::result<void> up{};
    REQUIRE(x.run(hub_bed::start(x, up)));
    REQUIRE(up.has_value());
    x.empty_at = at;
    device first_found, second_found;
    ended r, next;
    REQUIRE(x.run(enumerate_on(x, 2, first_found, r)));
    reached = x.turns > at;
    refused += r.kind == thrown::out_of_space;
    REQUIRE(x.run(enumerate_on(x, 3, second_found, next)));
    CHECK(next.kind == thrown::none);
    CHECK_EQ(second.address, 4);
    // The first is where it was sent, or its port is off.
    CHECK_EQ(x.model.port_[2].enabled, r.kind == thrown::none);
    if (r.kind == thrown::none)
      CHECK_EQ(x.fn.address, 3);
    CHECK_EQ(x.pool.available(), x.pool.count());
  }
  CHECK(refused > 0);
}

TEST_CASE("usb refused: a hub that is started again has no enumeration that broke off") {
  int refused = 0, at = 0;
  for (bool reached = true; reached; ++at) {
    hub_bed x;
    usb::testing::hub_model smaller{1};
    usb::testing::ecm_model second;
    x.hc.attach(&x.model);
    x.model.plug(2, &x.fn);
    smaller.plug(1, &second);
    io::result<void> up{};
    REQUIRE(x.run(hub_bed::start(x, up)));
    REQUIRE(up.has_value());
    x.empty_at = at;
    device found;
    ended r, next;
    REQUIRE(x.run(enumerate_on(x, 2, found, r)));
    reached = x.turns > at;
    refused += r.kind == thrown::out_of_space;
    x.empty_at = -1;
    x.hc.attach(&smaller); // the port that broke off is not on this one
    REQUIRE(x.run(hub_bed::start(x, up)));
    REQUIRE(up.has_value());
    REQUIRE(x.run(enumerate_on(x, 1, found, next)));
    CHECK(next.kind == thrown::none);
    CHECK_EQ(second.address, 2);
  }
  CHECK(refused > 0);
}

// Ports 2 and 3 of a started hub, for next_port_contract.
struct hub_ports : bed {
  static constexpr std::array<std::uint8_t, 2> numbers{2, 3};
  pool_type pool;
  usb::testing::breaking<usb::testing::hub_model> hub{std::uint8_t{4}};
  device on;
  ::hub driver{hc, ex, pool};

  hub_ports() {
    hc.attach(&hub);
    io::result<void> up{};
    REQUIRE(run(start(*this, up)));
    REQUIRE(up.has_value());
  }
  static task<void> start(hub_ports& x, io::result<void>& out) {
    const auto s = co_await x.reset_port();
    lease scratch = x.buffer();
    out = co_await enumerate(x.hc, x.ex, *s, 1, scratch, x.on, {});
    if (out)
      out = co_await x.driver.start(x.on, {});
  }
  task<io::result<void>> bring_up(int which, std::uint8_t address, lease& scratch, device& into,
                                  io::cancel_token stop) {
    return driver.enumerate_port(numbers[which], address, scratch, into, stop);
  }
  void plug(int which, usb::testing::named_device& f) { hub.plug(numbers[which], &f); }
  void unplug(int which) { hub.unplug(numbers[which]); }
  bool enabled(int which) { return hub.port_[numbers[which]].enabled; }
  auto& first_hub() { return hub; }
  lease buffer() { return pool.try_acquire(); }
};

TEST_CASE("usb refused: however an enumeration ends, the hub's next port gives its own device") {
  CHECK_EQ(usb::testing::next_port_contract<refused_frames::emptied_pool>(
               [] { return std::make_unique<hub_ports>(); }),
           std::string());
}

TEST_CASE("usb refused: a port whose reset is not known to be over is disabled once it must be") {
  hub_ports x;
  usb::testing::named_device fn(1);
  x.plug(0, fn);
  x.hub.how = usb::testing::breaks::lost_answer;
  x.hub.at = x.hub.seen + 2; // after the port's status and its change bit: the reset
  io::result<void> r{};
  time::instant ended{};
  const auto attempt = [](hub_ports& at, io::result<void>& out, time::instant& when) -> task<void> {
    lease scratch = at.buffer();
    device into;
    out = co_await at.bring_up(0, 5, scratch, into, {});
    when = at.world.now();
  };
  const time::instant begun = x.world.now();
  REQUIRE(x.run(attempt(x, r, ended)));
  CHECK(!r);
  CHECK_EQ(x.hub.resets, 1u);
  CHECK_EQ(x.hub.disables, 1u);
  CHECK(ended - begun >= hub_reset_longest);
}

TEST_CASE("usb refused: a device enumerated by its own steps is not turned off for the next one") {
  hub_ports x;
  usb::testing::named_device first(1), second(2);
  x.plug(0, first);
  x.plug(1, second);
  io::result<void> r{};
  const auto both = [](hub_ports& at, io::result<void>& out) -> task<void> {
    lease scratch = at.buffer();
    device into;
    const auto s = co_await at.driver.reset_port(hub_ports::numbers[0], {});
    out = co_await enumerate(at.hc, at.ex, *s, 5, scratch, into, {});
    if (out)
      out = co_await at.bring_up(1, 6, scratch, into, {});
  };
  REQUIRE(x.run(both(x, r)));
  CHECK(r.has_value());
  CHECK(x.enabled(0));
  CHECK_EQ(first.address, 5);
  CHECK_EQ(second.address, 6);
}

// --- a function kept up -------------------------------------------------------------------------

using root = cdc::root_path<sim_host, exec::executor>;

template <class Path>
struct kept_up : bed {
  static Path path_in(kept_up& x) {
    if constexpr (std::is_same_v<Path, root>)
      return Path(x.hc, x.ex);
    else
      return Path(x.hc, x.ex, x.pool);
  }
  kept_up() : path(path_in(*this)) {}
  pool_type pool;
  usb::testing::hub_model model{4};
  usb::testing::ecm_model fn;
  cdc::ecm_device<sim_host, exec::executor, 8> nic{hc, ex};
  Path path;
  cdc::supervisor<cdc::ecm_device<sim_host, exec::executor, 8>, Path, exec::executor, pool_type>
      sup{nic, path, ex, pool};
  io::cancel_source stop;
  bool behind_hub = false;

  void there(bool on) {
    if (behind_hub && on)
      model.plug(2, &fn);
    else if (behind_hub)
      model.unplug(2);
    else if (on)
      hc.attach(&fn);
    else
      hc.detach();
  }
  static task<void> script(kept_up& x) {
    co_await x.ex.sleep_for(time::seconds(4));
    CHECK(x.nic.ready());
    x.there(false);
    co_await x.ex.sleep_for(time::milliseconds(500));
    x.there(true);
    co_await x.ex.sleep_for(time::seconds(10));
    CHECK(x.nic.ready());
    CHECK(x.sup.stats().recoveries >= 1u);
    x.stop.request_cancel();
  }
  static task<void> first(kept_up& x, io::result<void>& out) { out = co_await x.sup.attempt({}); }
  static task<void> both(kept_up& x) { co_await when_all(x.sup.run(x.stop.token()), script(x)); }
};

// Runs a loss and its recovery with the frames refused for 3 s from each turn on.
template <class Bed>
void loss_refused_at_each_turn(void (*set_up)(Bed&)) {
  std::uint64_t refused = 0;
  int at = 0, named = 0; // the runs whose last error was the refused frame
  for (bool reached = true; reached; ++at) {
    auto made = std::make_unique<Bed>();
    Bed& x = *made;
    set_up(x);
    io::result<void> up{};
    REQUIRE(x.run(Bed::first(x, up)));
    REQUIRE(up.has_value());
    x.empty_at = at;
    x.empty_for = time::seconds(3);
    REQUIRE(x.run(Bed::both(x)));
    reached = x.turns > at;
    refused += x.sup.stats().no_memory;
    named += x.sup.last_error() == io::error::no_buffer_space;
    CHECK_EQ(x.sup.stats().no_scratch, 0u);
    CHECK_EQ(x.sup.stats().detach_timeouts, 0u);
    CHECK(x.sup.stats().no_memory <= 13u); // a wait after each: 3 s of 250 ms
    CHECK_EQ(x.nic.in_flight(), 0u);
    CHECK_EQ(x.pool.available(), x.pool.count());
  }
  CHECK(at > 10);
  CHECK(refused > 0);
  CHECK(named > 0);
}

using at_root = kept_up<root>;
using at_hub = kept_up<cdc::hub_path<sim_host, exec::executor, pool_type>>;

TEST_CASE("usb refused: a supervisor refused a frame brings the function back all the same") {
  loss_refused_at_each_turn<at_root>([](at_root& x) { x.there(true); });
  loss_refused_at_each_turn<at_hub>([](at_hub& x) {
    x.behind_hub = true;
    x.hc.attach(&x.model);
    x.there(true);
  });
}

// --- loops that read an interrupt endpoint ------------------------------------------------------

// Halts an endpoint while the pool is empty for a second, then gives the loop one more.
task<void> halts_while_empty(bed& x, bool& halted, io::cancel_source& stop) {
  co_await io::pause_until(x.ex, x.ex.now() + time::seconds(1), {});
  x.empty.emplace();
  halted = true;
  co_await io::pause_until(x.ex, x.ex.now() + time::seconds(1), {});
  // Where the clear's frame is part of the loop's, the clear was not refused.
  CHECK_EQ(halted, !vtr::testing::elides_awaited_frames);
  x.empty.reset();
  co_await io::pause_until(x.ex, x.ex.now() + time::seconds(1), {});
  CHECK(!halted);
  stop.request_cancel();
}
template <class Driver>
task<void> run_while(Driver& d, io::cancel_token stop, task<void> script) {
  co_await when_all(d.run(stop), std::move(script));
}

TEST_CASE("usb refused: a halted notification endpoint is cleared once there is a frame") {
  at_root x;
  x.there(true);
  io::result<void> up{};
  REQUIRE(x.run(at_root::first(x, up)));
  REQUIRE(up.has_value());
  REQUIRE(
      x.run(run_while(x.nic, x.stop.token(), halts_while_empty(x, x.fn.halted_notify, x.stop))));
  CHECK_EQ(x.nic.stats().halts, 1u);
  CHECK_EQ(x.nic.stats().no_memory == 0, vtr::testing::elides_awaited_frames);
  CHECK(x.nic.stats().no_memory <= 11u); // a wait after each: 1 s of 100 ms
  CHECK_EQ(x.nic.in_flight(), 0u);       // else no detach() would end again
}

task<void> start_keyboard(bed& x, pool_type& pool, device& d,
                          hid::keyboard<sim_host, exec::executor>& kbd, io::result<void>& out) {
  const auto s = co_await x.reset_port();
  lease buf = pool.try_acquire();
  out = co_await enumerate(x.hc, x.ex, *s, 1, buf, d, {});
  if (!out || !co_await read_configuration(x.hc, x.ex, d, 0, buf, {}))
    co_return;
  const hid::keyboard_function found = *hid::find_keyboard(buf.bytes());
  out = co_await kbd.start(d, found, std::move(buf), {});
}

TEST_CASE("usb refused: a halted keyboard is cleared once there is a frame, and types on") {
  bed x;
  usb::testing::keyboard_model fn;
  x.plug(fn);
  pool_type pool;
  device d;
  hid::keyboard<sim_host, exec::executor> kbd{x.hc, x.ex};
  io::result<void> up{};
  REQUIRE(x.run(start_keyboard(x, pool, d, kbd, up)));
  REQUIRE(up.has_value());
  REQUIRE(kbd.ready());
  fn.type(0x04);
  io::cancel_source stop;
  const auto script = [](bed& b, usb::testing::keyboard_model& k,
                         io::cancel_source& s) -> task<void> {
    co_await halts_while_empty(b, k.halted, s);
  };
  REQUIRE(x.run(run_while(kbd, stop.token(), script(x, fn, stop))));
  CHECK_EQ(kbd.stats().halts, 1u);
  CHECK_EQ(kbd.stats().no_memory == 0, vtr::testing::elides_awaited_frames);
  CHECK(kbd.stats().no_memory <= 101u); // a wait after each: 1 s of 10 ms
  CHECK_EQ(kbd.stats().reports, 2u);
}

// --- a teardown ---------------------------------------------------------------------------------

// A function that is found gone, and whose first detach() is refused a frame.
struct scripted_nic {
  bool up = false;
  int detaches = 0;
  [[nodiscard]] bool ready() const noexcept { return up; }
  [[nodiscard]] bool gone() const noexcept { return false; }
  task<io::result<void>> detach(io::cancel_token) {
    if (++detaches == 1)
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
    co_return io::result<void>{};
  }
  task<io::result<void>> start(int, int, lease, io::cancel_token) {
    CHECK_EQ(detaches, 2); // nothing of it is used again before it was torn down
    up = true;
    co_return io::result<void>{};
  }
};
struct scripted_path {
  int function() noexcept { return 0; }
  task<io::result<int>> attach(lease&, io::cancel_token) { co_return 0; }
  task<bool> present(io::cancel_token) { co_return true; }
};

TEST_CASE("usb refused: a detach that is refused a frame is made again before the bring-up") {
  bed x;
  pool_type pool;
  scripted_nic nic;
  scripted_path path;
  cdc::supervisor<scripted_nic, scripted_path, exec::executor, pool_type> sup{nic, path, x.ex,
                                                                              pool};
  io::cancel_source stop;
  const auto wait = [](bed& b, io::cancel_source& s) -> task<void> {
    co_await b.ex.sleep_for(time::seconds(5));
    s.request_cancel();
  };
  const auto both = [](auto& s, io::cancel_token t, task<void> w) -> task<void> {
    co_await when_all(s.run(t), std::move(w));
  };
  REQUIRE(x.run(both(sup, stop.token(), wait(x, stop))));
  CHECK(nic.up);
  CHECK_EQ(nic.detaches, 2);
  CHECK_EQ(sup.stats().no_memory, 1u);
  CHECK_EQ(sup.stats().recoveries, 1u);
}

} // namespace
