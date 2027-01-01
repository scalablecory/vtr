// e1000::card on a simulated PC, with both chips: a start against each thing that a card can do in
// it and its bound by a clock, frames with an interrupt, one that is shared, one that never fires
// and none, a card that is pulled out or reset while a receive waits or a frame is out, its cable
// through io::link_change, and every way to stop. After each case the card has given back all
// memory, mappings and buffers, does no DMA, and broke no rule of the model.
#include <vtr/coro/detached.hpp>
#include <vtr/e1000/card.hpp>
#include <vtr/e1000/testing/sim_pc.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

using namespace vtr;
using e1000::card_error;
using e1000::e1000e_chip;
using e1000::igb_chip;
using e1000::init_error;
using io::testing::thrown;

namespace {

using time::microseconds;
using time::milliseconds;
using time::seconds;

// How a call ended: the size of a frame or the code, the kind that was thrown, its words, and the
// time that it took.
struct ended {
  std::size_t bytes = 0;
  std::optional<errc> code{};
  thrown kind = thrown::none;
  std::string words{};
  time::duration took{};
};

constexpr std::size_t pool_size = 300;

// A PC with one card, a program's loop, and what each case has at its end.
template <class Chip>
struct bench {
  using pc_type = e1000::testing::sim_pc<Chip, sim::world>;
  using card_type = e1000::card<Chip, pc_type, exec::executor>;

  explicit bench(pci::interrupt_kind interrupts = pci::interrupt_kind::msix) {
    pc.add({}, interrupts);
  }
  ~bench() {
    card.shutdown();
    CHECK_EQ(buffers->available(), pool_size);
    CHECK_EQ(frames->available(), pool_size);
    clean();
    for (std::size_t n = 0; n < pc.cards().configuration().size(); ++n) {
      for (const char* broken : pc.card(n).violations)
        std::fprintf(stderr, "  the driver broke a rule: %s\n", broken);
      CHECK(pc.card(n).violations.empty());
      CHECK_EQ(pc.card(n).s.faults(), 0u);
    }
  }
  bench(const bench&) = delete;
  bench& operator=(const bench&) = delete;

  // Nothing is left of the card.
  void clean() {
    CHECK_EQ(pc.mappings().live, 0);
    CHECK_EQ(pc.mappings().live_static, 0);
    CHECK_EQ(pc.mappings().mismatched, 0);
    CHECK(!pc.card(0).opts().bus_master);
    CHECK(!card.ready());
  }

  sim::world world{};
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  pc_type pc{world};
  std::unique_ptr<fixed_buffer_pool<2048, pool_size>> buffers =
      std::make_unique<fixed_buffer_pool<2048, pool_size>>();
  std::unique_ptr<fixed_buffer_pool<2048, pool_size>> frames = // to send
      std::make_unique<fixed_buffer_pool<2048, pool_size>>();
  card_type card{pc, time, *buffers};
  e1000::card_options options{.interrupt = pc.line(0)};

  typename pc_type::chip_model::options& faults() { return pc.card(0).opts(); }
  void run(task<void> work) { exec::run(time, std::move(work), world, pc, card); }
  task<void> sleep(time::duration t) { co_await io::pause_until(time, time.now() + t, {}); }

  ended start() { return start(pc.place(0)); }
  ended start(std::optional<pci::address> place) {
    ended how;
    try {
      card.start(place, options);
    } catch (const failure& e) {
      note(how, e);
    }
    return how;
  }
  static void note(ended& how, const failure& e) {
    how.code = e.code();
    how.kind = io::testing::kind_of(e);
    how.words = e.what();
  }
  task<ended> receive(io::cancel_token stop = {}) {
    ended how;
    const time::instant from = time.now();
    try {
      auto got = co_await card.receive(buffers->try_acquire(), stop);
      if (got.status)
        how.bytes = *got.status;
      else
        how.code = got.status.error();
    } catch (const failure& e) {
      note(how, e);
    }
    how.took = time.now() - from;
    co_return how;
  }
  // Receives a frame of `bytes`.
  task<void> expect(std::size_t bytes) {
    const ended got = co_await receive();
    CHECK_EQ(got.bytes, bytes);
  }
  ended send(std::size_t size = 60) {
    ended how;
    try {
      lease frame = frames->try_acquire();
      std::ranges::fill(frame.append(static_cast<std::uint32_t>(size)), std::byte{0x11});
      if (const auto sent = card.try_transmit(std::move(frame)); !sent)
        how.code = sent.error();
    } catch (const failure& e) {
      note(how, e);
    }
    return how;
  }
  task<ended> link(io::cancel_token stop = {}) {
    ended how;
    const time::instant from = time.now();
    try {
      const auto in = co_await io::link_change(card, time, stop);
      if (in)
        how.bytes = *in ? 1 : 0;
      else
        how.code = in.error();
    } catch (const failure& e) {
      note(how, e);
    }
    how.took = time.now() - from;
    co_return how;
  }
};

// Starts a task that nobody waits for, and puts how it ended into `out`.
task<void> keep(task<ended> work, std::optional<ended>& out) { out = co_await std::move(work); }

// Runs `Body<Chip>(bench)` with each chip.
#define WITH_BOTH(name, body, ...)                                                                 \
  TEST_CASE("e1000 card: " name " (82574L)") {                                                     \
    bench<e1000e_chip> on{__VA_ARGS__};                                                            \
    on.run(body(on));                                                                              \
  }                                                                                                \
  TEST_CASE("e1000 card: " name " (82576)") {                                                      \
    bench<igb_chip> on{__VA_ARGS__};                                                               \
    on.run(body(on));                                                                              \
  }

template <class Chip>
task<void> works(bench<Chip>& b) {
  const auto place = b.pc.first(e1000::is_card<Chip>);
  REQUIRE(place.has_value());
  CHECK(*place == b.pc.place(0));
  CHECK_EQ(b.start(place).words, "");
  CHECK(b.card.ready());
  CHECK(b.card.place() == place);
  CHECK(b.card.mac() == b.faults().mac);
  CHECK_EQ(b.buffers->available(), pool_size - 255);
  CHECK(!b.send().code);
  CHECK_EQ(b.pc.card(0).sent.size(), 1u);
  std::optional<ended> got;
  start_detached(keep(b.receive(), got));
  co_await b.sleep(milliseconds(30));
  CHECK(!got);
  b.pc.wire_frame(64);
  co_await b.sleep(microseconds(1));
  REQUIRE(got.has_value());
  CHECK_EQ(got->bytes, 64u);
  CHECK(got->took == milliseconds(30));
  CHECK_EQ(b.pc.interrupts(0), 1u);
  b.card.shutdown();
  b.clean();
  const ended off = b.send();
  CHECK(off.code == errc::closed);
  CHECK(off.kind == thrown::state_conflict);
  CHECK_EQ(b.start().words, "");
  b.pc.wire_frame(65);
  co_await b.expect(65);
}

template <class Chip>
task<void> refuses(bench<Chip>& b) {
  ended how = b.start(std::nullopt);
  CHECK(how.code == errc::not_connected);
  CHECK(how.kind == thrown::io_failure);
  CHECK_EQ(how.words, e1000::describe(card_error::nobody));
  how = b.start(b.pc.place(9)); // an empty slot
  CHECK(how.code == errc::not_connected);
  CHECK_EQ(how.words, pci::describe(pci::open_error::absent));
  CHECK(!b.card.ready());
  co_return;
}

template <class Chip>
task<void> has_no_msix(bench<Chip>& b) {
  const auto resets = b.pc.card(0).resets;
  const ended how = b.start();
  CHECK(how.code == errc::unsupported);
  CHECK(how.kind == thrown::invalid_argument);
  CHECK_EQ(how.words, e1000::describe(card_error::no_interrupts));
  b.clean();
  CHECK_EQ(b.pc.card(0).resets, resets);
  b.options.interrupt = {};
  CHECK_EQ(b.start().words, "");
  // Polled: a frame waits for a tenth of a millisecond at most.
  std::optional<ended> got;
  start_detached(keep(b.receive(), got));
  co_await b.sleep(microseconds(250));
  b.pc.wire_frame(64);
  co_await b.sleep(e1000::poll_period + microseconds(1));
  REQUIRE(got.has_value());
  CHECK_EQ(got->bytes, 64u);
}

template <class Chip>
task<void> fails_half_way(bench<Chip>& b) {
  using faults = typename bench<Chip>::pc_type::chip_model::options;
  struct row {
    const char* what;
    void (*fault)(faults&);
    init_error why;
    errc code;
    thrown kind = thrown::io_failure;
    bool of_82576 = false;
  };
  const row rows[] = {
      {"does not reset", [](faults& f) { f.reset_sticks = true; }, init_error::reset_timeout,
       errc::timed_out},
      {"has no address", [](faults& f) { f.mac_valid = false; }, init_error::no_mac,
       errc::io_failure},
      {"has a silent PHY", [](faults& f) { f.mdic_never_ready = true; }, init_error::phy_timeout,
       errc::timed_out, thrown::io_failure, true},
      {"does not switch its queues on", [](faults& f) { f.queue_never_enables = true; },
       init_error::queue_timeout, errc::timed_out, thrown::io_failure, true},
  };
  for (const row& r : rows) {
    if (r.of_82576 && !std::is_same_v<Chip, igb_chip>)
      continue;
    const faults good = b.faults();
    r.fault(b.faults());
    const ended how = b.start();
    if (how.words != e1000::describe(r.why))
      std::fprintf(stderr, "  a card that %s: %s\n", r.what, how.words.c_str());
    CHECK_EQ(how.words, e1000::describe(r.why));
    CHECK(how.code == r.code);
    CHECK(how.kind == r.kind);
    b.clean();
    CHECK_EQ(b.buffers->available(), pool_size);
    b.faults() = good;
    CHECK_EQ(b.start().words, "");
    b.card.shutdown();
  }
  // It goes away in the start.
  b.faults().removed_by_reset = true;
  ended how = b.start();
  CHECK(how.code == errc::not_connected);
  CHECK(how.kind == thrown::io_failure);
  b.clean();
  b.faults().removed_by_reset = b.faults().removed = false;
  // The rings cannot be mapped, and there are too few buffers.
  b.pc.mappings().refuse_static = true;
  how = b.start();
  CHECK(how.code == errc::no_space);
  CHECK(how.kind == thrown::out_of_space);
  b.clean();
  b.pc.mappings().refuse_static = false;
  {
    std::vector<lease> taken;
    for (std::size_t i = 0; i < pool_size - 254; ++i)
      taken.push_back(b.buffers->try_acquire());
    how = b.start();
    CHECK(how.code == errc::no_space);
    CHECK(how.kind == thrown::out_of_space);
    CHECK_EQ(how.words, e1000::describe(init_error::no_buffers));
    b.clean();
  }
  CHECK_EQ(b.start().words, "");
  b.pc.wire_frame(64);
  co_await b.expect(64);
}

template <class Chip>
task<void> line_is_dead(bench<Chip>& b) {
  b.pc.break_line(0);
  CHECK_EQ(b.start().words, "");
  for (int i = 0; i < 3; ++i) {
    std::optional<ended> got;
    start_detached(keep(b.receive(), got));
    co_await b.sleep(milliseconds(10));
    b.pc.wire_frame(64);
    co_await b.sleep(e1000::status_period);
    REQUIRE(got.has_value());
    CHECK_EQ(got->bytes, 64u);
    CHECK(got->took <= e1000::status_period);
  }
}

template <class Chip>
task<void> line_is_shared(bench<Chip>& b) {
  b.pc.add();
  const auto buffers = std::make_unique<fixed_buffer_pool<2048, 256>>();
  typename bench<Chip>::card_type second(b.pc, b.time, *buffers);
  CHECK_EQ(b.start().words, "");
  second.start(b.pc.place(1), {.interrupt = b.pc.line(0)});
  std::optional<ended> got;
  start_detached(keep(b.receive(), got));
  co_await b.sleep(milliseconds(1));
  b.pc.wire_frame(70, 1); // the other's: this one looks, and finds nothing
  co_await b.sleep(milliseconds(1));
  CHECK(!got);
  b.pc.wire_frame(71, 0);
  co_await b.sleep(microseconds(1));
  REQUIRE(got.has_value());
  CHECK_EQ(got->bytes, 71u);
  CHECK_EQ(b.pc.interrupts(0), 2u);
  auto other = co_await second.receive(buffers->try_acquire());
  REQUIRE(other.status.has_value());
  CHECK_EQ(*other.status, 70u);
}

template <class Chip>
task<void> pulled_out(bench<Chip>& b) {
  CHECK_EQ(b.start().words, "");
  std::optional<ended> got;
  start_detached(keep(b.receive(), got));
  co_await b.sleep(milliseconds(10));
  b.pc.pull(0);
  co_await b.sleep(e1000::status_period);
  REQUIRE(got.has_value());
  CHECK(got->code == errc::io_failure);
  CHECK(got->kind == thrown::io_failure);
  CHECK(!b.card.ready());
  CHECK(!b.card.link_up());
  CHECK_EQ(b.card.facts().stats().removals, 1u);
  CHECK(b.send().code == errc::io_failure);
  CHECK(b.start().code == errc::not_connected);
  b.clean();
  b.pc.plug(0);
  CHECK_EQ(b.start().words, "");
  b.pc.wire_frame(64);
  co_await b.expect(64);
  // Out and in again before anybody looked.
  std::optional<ended> second;
  start_detached(keep(b.receive(), second));
  co_await b.sleep(milliseconds(10));
  b.pc.pull(0);
  b.pc.plug(0);
  co_await b.sleep(e1000::status_period);
  REQUIRE(second.has_value());
  CHECK(second->code == errc::io_failure);
  CHECK_EQ(b.start().words, "");
}

// A card that was out has no address, and only the place where it was knows the one it had.
template <class Chip>
task<void> goes_to_another_place(bench<Chip>& b) {
  b.pc.add();
  CHECK_EQ(b.start().words, "");
  b.pc.pull(1);
  b.pc.plug(1);
  const ended how = b.start(b.pc.place(1));
  CHECK_EQ(how.words, pci::describe(pci::open_error::unreachable));
  CHECK(how.code == errc::unsupported);
  b.clean();
  CHECK_EQ(b.start().words, "");
  co_return;
}

template <class Chip>
task<void> pulled_out_while_it_sends(bench<Chip>& b) {
  CHECK_EQ(b.start().words, "");
  b.pc.unplug_cable(); // so that the frames stay
  int sent = 0;
  ended how;
  while (!(how = b.send()).code)
    ++sent;
  CHECK_EQ(sent, 255);
  CHECK(how.code == errc::no_buffer_space); // it is there, and its ring is full
  CHECK(how.kind == thrown::none);
  b.pc.pull(0);
  how = b.send();
  CHECK(how.code == errc::io_failure);
  CHECK(how.kind == thrown::io_failure);
  b.card.shutdown();
  b.clean();
  // Nobody sends or receives: the frame that is out is a reason to look.
  b.pc.plug(0);
  CHECK_EQ(b.start().words, "");
  b.pc.unplug_cable();
  CHECK(!b.send().code);
  b.pc.pull(0);
  co_await b.sleep(e1000::status_period + milliseconds(1));
  CHECK(!b.card.ready());
}

template <class Chip>
task<void> reset_by_itself(bench<Chip>& b) {
  CHECK_EQ(b.start().words, "");
  std::optional<ended> got;
  start_detached(keep(b.receive(), got));
  co_await b.sleep(milliseconds(10));
  b.pc.card(0).power_on();
  co_await b.sleep(e1000::status_period);
  REQUIRE(got.has_value());
  CHECK(got->code == errc::io_failure);
  CHECK(got->kind == thrown::io_failure);
  CHECK_EQ(b.card.facts().stats().removals, 0u);
  CHECK_EQ(b.start().words, "");
  b.pc.wire_frame(64);
  co_await b.expect(64);
}

template <class Chip>
task<void> stops(bench<Chip>& b) {
  CHECK_EQ(b.start().words, "");
  io::cancel_source stop;
  std::optional<ended> canceled;
  start_detached(keep(b.receive(stop.token()), canceled));
  co_await b.sleep(milliseconds(10));
  stop.request_cancel();
  CHECK(b.card.next_deadline() == b.time.now()); // the loop looks before it sleeps
  co_await b.sleep(e1000::status_period * 2);    // nothing else wakes the program
  REQUIRE(canceled.has_value());
  CHECK(canceled->code == errc::canceled);
  CHECK(canceled->kind == thrown::none);
  CHECK(canceled->took == milliseconds(10));
  std::optional<ended> closed;
  start_detached(keep(b.receive(), closed));
  co_await b.sleep(milliseconds(10));
  b.card.shutdown();
  co_await b.sleep(microseconds(1));
  REQUIRE(closed.has_value());
  CHECK(closed->code == errc::closed);
  CHECK(closed->kind == thrown::state_conflict);
  CHECK(closed->took == milliseconds(10));
  // One that does not reset any more: its DMA ends at the PCI function, and the program goes on.
  CHECK_EQ(b.start().words, "");
  b.faults().reset_sticks = true;
  b.card.shutdown();
  b.clean();
  CHECK_EQ(b.buffers->available(), pool_size);
  b.faults().reset_sticks = false;
  CHECK_EQ(b.start().words, "");
}

template <class Chip>
task<void> tells_of_its_cable(bench<Chip>& b) {
  CHECK_EQ(b.start().words, "");
  CHECK(b.card.link_up());
  std::optional<ended> out;
  start_detached(keep(b.link(), out));
  co_await b.sleep(seconds(3));
  CHECK(!out);
  b.pc.unplug_cable();
  co_await b.sleep(io::link_look_period);
  REQUIRE(out.has_value());
  CHECK(!out->code);
  CHECK_EQ(out->bytes, 0u);
  CHECK(!b.card.link_up());
  b.pc.plug_cable();
  const ended in = co_await b.link();
  CHECK_EQ(in.bytes, 1u);
  CHECK(in.took == time::duration{}); // it looks at once
  io::cancel_source stop;
  std::optional<ended> canceled;
  start_detached(keep(b.link(stop.token()), canceled));
  co_await b.sleep(milliseconds(10));
  stop.request_cancel();
  co_await b.sleep(microseconds(1));
  REQUIRE(canceled.has_value());
  CHECK(canceled->code == errc::canceled);
  CHECK(canceled->took == milliseconds(10));
  std::optional<ended> gone;
  start_detached(keep(b.link(), gone));
  co_await b.sleep(milliseconds(10));
  b.pc.pull(0);
  co_await b.sleep(io::link_look_period);
  REQUIRE(gone.has_value());
  CHECK(gone->code == errc::io_failure);
  CHECK(gone->kind == thrown::io_failure);
}

// A clock that goes on by `step` at each look, as a real one does while a driver waits.
struct running_clock {
  time::instant at{};
  time::duration step = microseconds(20);
  std::uint64_t looks = 0;
  time::instant now() noexcept {
    ++looks;
    return at += step;
  }
};

} // namespace

TEST_CASE("e1000 card: each error has words, a code and a kind") {
  CHECK_EQ(testing::error_text_fault(card_error::nobody, card_error::no_memory), "");
  CHECK(e1000::to_errc(card_error::nobody) == errc::not_connected);
  CHECK(e1000::to_errc(card_error::no_interrupts) == errc::unsupported);
  CHECK(e1000::to_errc(card_error::no_memory) == errc::no_space);
  CHECK(e1000::to_errc(init_error::bad_config) == errc::invalid_argument);
  CHECK(e1000::to_errc(init_error::no_memory) == errc::no_space);
  CHECK(e1000::to_errc(init_error::no_buffers) == errc::no_space);
  CHECK(e1000::to_errc(init_error::reset_timeout) == errc::timed_out);
  CHECK(e1000::to_errc(init_error::phy_timeout) == errc::timed_out);
  CHECK(e1000::to_errc(init_error::queue_timeout) == errc::timed_out);
  CHECK(e1000::to_errc(init_error::no_mac) == errc::io_failure);
}

template <class Chip>
task<void> counts_places(bench<Chip>& b) {
  CHECK_EQ(b.card.tx_places(), 0u); // before the start
  CHECK_EQ(b.card.tx_in_flight(), 0u);
  CHECK_EQ(b.start().words, "");
  const std::size_t places = b.card.tx_places();
  CHECK_EQ(places, 255u);
  b.pc.card(0).tx_paused = true;
  for (std::size_t i = 0; i < places; ++i)
    CHECK(!b.send().code);
  CHECK_EQ(b.card.tx_in_flight(), places);
  CHECK(!b.card.has_room(1));
  CHECK(b.send().code == errc::no_buffer_space);
  b.pc.card(0).run_tx();
  CHECK(b.card.has_room(places));
  CHECK_EQ(b.card.tx_in_flight(), 0u); // without a poll or another send
  CHECK_EQ(b.frames->available(), pool_size);
  b.card.shutdown();
  CHECK_EQ(b.card.tx_places(), 0u);
  CHECK_EQ(b.card.tx_in_flight(), 0u);
  co_return;
}

WITH_BOTH("it is found, started, sends and receives, and gives everything back", works)
WITH_BOTH("it says how many frames it has places for, and how many it has", counts_places)
WITH_BOTH("a start with nobody there", refuses)
WITH_BOTH("one that has MSI alone is polled, and says so", has_no_msix, pci::interrupt_kind::msi)
WITH_BOTH("one that sends no interrupts is polled", has_no_msix, pci::interrupt_kind::none)
WITH_BOTH("a start that fails half way says why, holds nothing, and the next one works",
          fails_half_way)
WITH_BOTH("a line that never fires makes a frame a second late at most", line_is_dead)
WITH_BOTH("a line that two cards share", line_is_shared)
WITH_BOTH("pulled out while a receive waits, and back", pulled_out)
WITH_BOTH("another card does not get the address of the last one", goes_to_another_place)
WITH_BOTH("pulled out while it sends", pulled_out_while_it_sends)
WITH_BOTH("a reset that nobody asked for ends the receive", reset_by_itself)
WITH_BOTH("a receive that is canceled, a shutdown, and one that the card does not follow", stops)
WITH_BOTH("its cable, by io::link_change", tells_of_its_cable)

TEST_CASE("e1000 card: a broken card holds the core for 1.1 seconds of the clock") {
  sim::world world;
  running_clock clock;
  exec::executor time{time::clock_ref(clock)};
  e1000::testing::sim_pc<igb_chip, sim::world> pc(world);
  pc.add({.reset_sticks = true, .master_never_stops = true});
  auto buffers = std::make_unique<fixed_buffer_pool<2048, 1>>();
  e1000::igb_card card(pc, time, *buffers);
  const time::instant from = clock.at;
  bool threw = false;
  try {
    card.start(pc.place(0));
  } catch (const io_failure& e) {
    threw = e.is(init_error::reset_timeout);
  }
  CHECK(threw);
  // 100 ms for its bus mastering, 1 s for its reset; far fewer looks than the 1.1 million reads
  // that nic_device allows by itself.
  CHECK(clock.at - from >= milliseconds(1100));
  CHECK(clock.at - from < milliseconds(1101));
  CHECK(clock.looks < 60'000);
}
