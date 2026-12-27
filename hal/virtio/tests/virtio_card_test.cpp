// virtio::card on a simulated PC: a start against each thing that a card can do in it, frames with
// an interrupt, one that is shared, one that never fires and none, a card that gives up or is
// pulled out while a receive waits, its cable through io::link_change, and every way to stop. After
// each case the card has given back all memory, mappings and buffers, does no DMA, and broke no
// rule of the model.
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/card.hpp>
#include <vtr/virtio/testing/sim_pc.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace vtr;
using io::testing::thrown;
using virtio::card_error;
using virtio::init_error;
using virtio::testing::sim_card_options;
using virtio::testing::sim_net_model;

namespace {

using time::microseconds;
using time::milliseconds;
using time::seconds;

constexpr time::duration look_period = seconds(1);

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
using pool_type = fixed_buffer_pool<2048, pool_size>;

// A PC with one card, a program's loop, and what each case has at its end.
struct bench {
  using pc_type = virtio::testing::sim_pc<sim::world>;
  using card_type = virtio::card<pc_type, exec::executor>;

  explicit bench(const sim_card_options& first = {}) { pc.add_card(first); }
  ~bench() {
    card->shutdown();
    CHECK_EQ(buffers->available(), pool_size);
    CHECK_EQ(frames->available(), pool_size);
    clean();
    for (std::size_t n = 0; n < pc.cards().configuration().size(); ++n) {
      for (const char* broken : pc.card(n).violations)
        std::fprintf(stderr, "  the driver broke a rule: %s\n", broken);
      CHECK(pc.card(n).violations.empty());
    }
  }
  bench(const bench&) = delete;
  bench& operator=(const bench&) = delete;

  // Nothing is left of the card.
  void clean() {
    CHECK_EQ(pc.mappings().live, 0);
    CHECK_EQ(pc.mappings().live_static, 0);
    CHECK_EQ(pc.mappings().mismatched, 0);
    CHECK(!pc.has_bus(0));
    CHECK(!card->ready());
  }

  sim::world world{};
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  pc_type pc{world};
  std::unique_ptr<pool_type> buffers = std::make_unique<pool_type>();
  std::unique_ptr<pool_type> frames = std::make_unique<pool_type>(); // to send
  std::unique_ptr<card_type> card = std::make_unique<card_type>(pc, time, *buffers);
  virtio::card_options options{.interrupt = pc.line(0)};

  void run(task<void> work) { exec::run(time, std::move(work), world, pc, *card); }
  task<void> sleep(time::duration t) { co_await io::pause_until(time, time.now() + t, {}); }
  // A frame of `bytes` comes over the wire.
  void wire(std::size_t bytes, std::size_t slot = 0) {
    pc.deliver(slot, std::vector<std::byte>(bytes, std::byte{0x22}));
  }

  static void note(ended& how, const failure& e) {
    how.code = e.code();
    how.kind = io::testing::kind_of(e);
    how.words = e.what();
  }
  ended start() { return start(pc.place(0)); }
  ended start(std::optional<pci::address> place) {
    ended how;
    try {
      card->start(place, options);
    } catch (const failure& e) {
      note(how, e);
    }
    return how;
  }
  task<ended> receive(io::cancel_token stop = {}) {
    ended how;
    const time::instant from = time.now();
    try {
      auto got = co_await card->receive(frames->try_acquire(), stop);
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
      if (const auto sent = card->try_transmit(std::move(frame)); !sent)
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
      const auto in = co_await io::link_change(*card, time, stop);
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

} // namespace

static_assert(io::packet_device<bench::card_type>);
static_assert(exec::tells_deadline<bench::card_type>);

TEST_CASE("virtio card: each error has words, a code and a kind") {
  CHECK_EQ(testing::error_text_fault(card_error::nobody, card_error::no_memory), "");
  CHECK(virtio::to_errc(card_error::nobody) == errc::not_connected);
  CHECK(virtio::to_errc(card_error::no_registers) == errc::unsupported);
  CHECK(virtio::to_errc(card_error::no_interrupts) == errc::unsupported);
  CHECK(virtio::to_errc(card_error::no_memory) == errc::no_space);
  CHECK(virtio::to_errc(init_error::reset_timeout) == errc::timed_out);
  CHECK(virtio::to_errc(init_error::no_buffers) == errc::no_space);
  CHECK(virtio::to_errc(init_error::config_unstable) == errc::io_failure);
  CHECK(virtio::to_errc(init_error::no_version_1) == errc::unsupported);
}

TEST_CASE("virtio card: it is found, started, sends and receives, and gives everything back") {
  CHECK(sizeof(bench::card_type) < 32 * 1024); // USAGE.md, "What it costs"
  CHECK(bench::card_type::device_type::memory_needed(virtio::max_queue) <= 8 * 4096);
  bench on;
  (void)on.pc.add_card();
  on.run([](bench& b) -> task<void> {
    const auto place = b.pc.first(virtio::is_card);
    REQUIRE(place.has_value());
    CHECK(*place == b.pc.place(0));
    CHECK_EQ(b.start(place).words, "");
    CHECK(b.card->ready());
    CHECK(b.card->link_up());
    CHECK(b.card->place() == place);
    CHECK(!b.send().code);
    CHECK_EQ(b.pc.card(0).sent.size(), 1u);
    std::optional<ended> got;
    start_detached(keep(b.receive(), got));
    co_await b.sleep(milliseconds(30));
    CHECK(!got);
    b.wire(64);
    co_await b.sleep(microseconds(1));
    REQUIRE(got.has_value());
    CHECK_EQ(got->bytes, 64u);
    CHECK(got->took == milliseconds(30));
    CHECK_EQ(b.pc.interrupts(0), 1u);
    b.card->shutdown();
    b.clean();
    CHECK_EQ(b.buffers->available(), pool_size);
    const ended off = b.send();
    CHECK(off.code == errc::closed);
    CHECK(off.kind == thrown::state_conflict);
    CHECK_EQ(b.start().words, "");
    b.wire(65);
    co_await b.expect(65);
  }(on));
}

TEST_CASE("virtio card: a start that fails says why, holds nothing, and the next one works") {
  struct row {
    const char* what;
    sim_net_model::options card;
    init_error why;
    errc code;
    thrown kind;
  };
  const row rows[] = {
      {"does not reset",
       {.never_resets = true},
       init_error::reset_timeout,
       errc::timed_out,
       thrown::io_failure},
      {"is older than virtio 1.0",
       {.features = 0},
       init_error::no_version_1,
       errc::unsupported,
       thrown::invalid_argument},
      {"refuses the features",
       {.reject_features = true},
       init_error::features_rejected,
       errc::unsupported,
       thrown::invalid_argument},
      {"changes all the time",
       {.config_never_settles = true},
       init_error::config_unstable,
       errc::io_failure,
       thrown::io_failure},
  };
  for (const row& r : rows) {
    bench on({.device = r.card});
    (void)on.pc.add_card();
    on.run([](bench& b, const row& wanted) -> task<void> {
      const ended how = b.start();
      if (how.words != virtio::describe(wanted.why))
        std::fprintf(stderr, "  a card that %s: %s\n", wanted.what, how.words.c_str());
      CHECK_EQ(how.words, virtio::describe(wanted.why));
      CHECK(how.code == wanted.code);
      CHECK(how.kind == wanted.kind);
      b.clean();
      CHECK_EQ(b.buffers->available(), pool_size);
      CHECK_EQ(b.start(b.pc.place(1)).words, "");
      b.wire(64, 1);
      co_await b.expect(64);
    }(on, r));
  }
}

TEST_CASE("virtio card: a start with nobody there, or a card that cannot do what it is asked") {
  bench on;
  (void)on.pc.add_card({.interrupts = false});
  on.run([](bench& b) -> task<void> {
    ended how = b.start(std::nullopt);
    CHECK(how.code == errc::not_connected);
    CHECK(how.kind == thrown::io_failure);
    CHECK_EQ(how.words, virtio::describe(card_error::nobody));
    how = b.start(b.pc.place(9)); // an empty slot
    CHECK(how.code == errc::not_connected);
    CHECK_EQ(how.words, pci::describe(pci::open_error::absent));
    b.pc.mappings().refuse_static = true;
    how = b.start();
    CHECK(how.code == errc::no_space);
    CHECK(how.kind == thrown::out_of_space);
    b.clean();
    b.pc.mappings().refuse_static = false;
    {
      std::vector<lease> taken;
      for (std::size_t i = 0; i < pool_size - 255; ++i)
        taken.push_back(b.buffers->try_acquire());
      how = b.start();
      CHECK(how.code == errc::no_space);
      CHECK_EQ(how.words, virtio::describe(init_error::no_buffers));
      b.clean();
    }
    CHECK_EQ(b.buffers->available(), pool_size);
    how = b.start(b.pc.place(1));
    CHECK(how.code == errc::unsupported);
    CHECK(how.kind == thrown::invalid_argument);
    CHECK_EQ(how.words, virtio::describe(card_error::no_interrupts));
    b.options.interrupt = {};
    CHECK_EQ(b.start(b.pc.place(1)).words, "");
    // Polled: a frame waits for a tenth of a millisecond at most.
    CHECK(b.card->next_deadline() == time::instant::max());
    std::optional<ended> got;
    start_detached(keep(b.receive(), got));
    co_await b.sleep(microseconds(250));
    b.wire(64, 1);
    co_await b.sleep(microseconds(101));
    REQUIRE(got.has_value());
    CHECK_EQ(got->bytes, 64u);
  }(on));
}

TEST_CASE("virtio card: a line that never fires makes a frame a second late at most") {
  bench on;
  on.pc.break_line(0);
  on.run([](bench& b) -> task<void> {
    CHECK_EQ(b.start().words, "");
    for (int i = 0; i < 3; ++i) {
      std::optional<ended> got;
      start_detached(keep(b.receive(), got));
      co_await b.sleep(milliseconds(10));
      b.wire(64);
      co_await b.sleep(look_period);
      REQUIRE(got.has_value());
      CHECK_EQ(got->bytes, 64u);
    }
  }(on));
}

TEST_CASE("virtio card: a line that two cards share") {
  bench on;
  (void)on.pc.add_card();
  const auto buffers = std::make_unique<pool_type>();
  const auto second = std::make_unique<bench::card_type>(on.pc, on.time, *buffers);
  on.run([](bench& b, bench::card_type& beside) -> task<void> {
    CHECK_EQ(b.start().words, "");
    beside.start(b.pc.place(1), {.interrupt = b.pc.line(0)});
    std::optional<ended> got;
    start_detached(keep(b.receive(), got));
    co_await b.sleep(milliseconds(1));
    b.wire(70, 1); // the other's: this one looks, and finds nothing
    co_await b.sleep(milliseconds(1));
    CHECK(!got);
    b.wire(71);
    co_await b.sleep(microseconds(1));
    REQUIRE(got.has_value());
    CHECK_EQ(got->bytes, 71u);
    CHECK_EQ(b.pc.interrupts(0), 2u);
    auto other = co_await beside.receive(b.frames->try_acquire());
    REQUIRE(other.status.has_value());
    CHECK_EQ(*other.status, 70u);
  }(on, *second));
}

TEST_CASE("virtio card: one that gives up or is pulled out ends the receive within a second") {
  for (const bool pulled : {false, true}) {
    bench on;
    on.run([](bench& b, bool out) -> task<void> {
      CHECK_EQ(b.start().words, "");
      for (int round = 0; round < 3; ++round) {
        std::optional<ended> got;
        start_detached(keep(b.receive(), got));
        co_await b.sleep(milliseconds(10));
        if (out)
          b.pc.pull(0);
        else
          b.pc.give_up(0);
        co_await b.sleep(look_period);
        REQUIRE(got.has_value());
        CHECK(got->code == errc::io_failure);
        CHECK(got->kind == thrown::io_failure);
        CHECK(!b.card->ready());
        CHECK(!b.pc.has_bus(0));
        CHECK(b.send().code == errc::io_failure);
        if (out) {
          CHECK(b.start().code == errc::not_connected);
          b.clean();
          b.pc.plug(0);
        }
        CHECK_EQ(b.start().words, "");
        b.wire(64);
        co_await b.expect(64);
      }
    }(on, pulled));
  }
}

TEST_CASE("virtio card: a receive that is canceled, and one that a shutdown ends") {
  bench on;
  on.run([](bench& b) -> task<void> {
    CHECK_EQ(b.start().words, "");
    io::cancel_source stop;
    std::optional<ended> canceled;
    start_detached(keep(b.receive(stop.token()), canceled));
    co_await b.sleep(milliseconds(10));
    stop.request_cancel();
    CHECK(b.card->next_deadline() == b.time.now()); // the loop looks before it sleeps
    co_await b.sleep(look_period * 2);              // nothing else wakes the program
    REQUIRE(canceled.has_value());
    CHECK(canceled->code == errc::canceled);
    CHECK(canceled->took == milliseconds(10));
    std::optional<ended> closed;
    start_detached(keep(b.receive(), closed));
    co_await b.sleep(milliseconds(10));
    b.card->shutdown();
    co_await b.sleep(look_period * 2);
    REQUIRE(closed.has_value());
    CHECK(closed->code == errc::closed);
    CHECK(closed->kind == thrown::state_conflict);
    CHECK(closed->took == milliseconds(10));
  }(on));
}

TEST_CASE("virtio card: its cable, by io::link_change") {
  bench on;
  on.run([](bench& b) -> task<void> {
    CHECK_EQ(b.start().words, "");
    CHECK(b.card->link_up());
    std::optional<ended> out;
    start_detached(keep(b.link(), out));
    co_await b.sleep(seconds(3));
    CHECK(!out);
    b.pc.cable(0, false);
    co_await b.sleep(io::link_look_period);
    REQUIRE(out.has_value());
    CHECK(!out->code);
    CHECK_EQ(out->bytes, 0u);
    CHECK(!b.card->link_up());
    b.pc.cable(0, true);
    const ended in = co_await b.link();
    CHECK_EQ(in.bytes, 1u);
    std::optional<ended> gone;
    start_detached(keep(b.link(), gone));
    co_await b.sleep(milliseconds(10));
    b.pc.pull(0);
    co_await b.sleep(io::link_look_period);
    REQUIRE(gone.has_value());
    CHECK(gone->code == errc::io_failure);
  }(on));
}
