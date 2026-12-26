// drive: changed(), on the virtual clock: which cards it tells and when, a stop, a slot without the
// wire, and what a drive that is held open does after another card was put in.
#include "kit.hpp"

#include <cstdio>
#include <functional>
#include <memory>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>

using namespace drive_tests;
using drive_error = vtr::drive::error;

namespace {

constexpr std::string_view ours = "/log.csv";

// The slot with a wire that tells of cards, as sd::card and usb::stick have it.
class telling_slot : public slot {
public:
  explicit telling_slot(exec::executor& on) noexcept : timers_(&on) {}
  std::optional<std::uint32_t> sign = 0;
  [[nodiscard]] std::optional<std::uint32_t> medium_sign() const noexcept { return sign; }
  [[nodiscard]] exec::executor& timers() const noexcept { return *timers_; }

private:
  exec::executor* timers_;
};
using telling_drive = kit::drive<telling_slot>;
static_assert(drive::detail::tells_of_medium<telling_slot>);
static_assert(!drive::detail::tells_of_medium<slot>);

struct rig {
  explicit rig(drive::options how = {.ours = ours}) : in(loop), on(in, how) {}
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor loop{time::clock_ref(clock)};
  telling_slot in;
  telling_drive on;

  // Another card, or the same one again; none.
  void put(card& one) {
    in.put(one);
    in.sign = 2 * ++inserted + 1;
  }
  void pull() {
    in.put(nullptr);
    in.sign = 0;
  }
  // Everything that happens in `ms` milliseconds.
  void go(int ms) {
    const time::instant end = world.now() + time::milliseconds(ms);
    for (;;) {
      bool any = loop.fire_timers() > 0;
      any |= loop.run_ready(64) > 0;
      any |= in.poll();
      if (any)
        continue;
      const time::instant next = loop.next_timer();
      if (next > end)
        break;
      world.wait(next);
    }
    world.wait(end);
  }
  // One call.
  template <class T>
  auto call(task<T> work) {
    return run(in, std::move(work));
  }

private:
  std::uint32_t inserted = 0;
};

// Says when changed() told a card, and how it ended; stopped at the end of its scope.
struct greeter {
  rig* on;
  unsigned told = 0;
  bool stopped = false;
  std::function<task<void>()> greet;
  io::cancel_source stop;
  outcome<nothing> end;
  bool done = false;

  explicit greeter(rig& r) : on(&r) { REQUIRE(start_detached(watch(loop(r, *this), end, done))); }
  greeter(const greeter&) = delete;
  greeter& operator=(const greeter&) = delete;
  ~greeter() {
    stop.request_cancel();
    on->go(0);
    CHECK(done);
  }
  static task<void> loop(rig& r, greeter& me) {
    for (;;) {
      const bool is_new = co_await r.on.changed(me.stop.token());
      if (!is_new)
        break;
      ++me.told;
      if (me.greet)
        co_await me.greet();
    }
    me.stopped = true;
  }
};

card made(std::string_view text) {
  card one(4096);
  rig r;
  r.put(one);
  REQUIRE(r.call(r.on.erase_and_format()).ok());
  REQUIRE(r.call(r.on.append(ours, text)).ok());
  return card(one.bytes());
}

std::string log_of(rig& r) {
  std::array<char, 100> memory;
  const auto got = r.call(r.on.load(ours, std::span<char>(memory)));
  return got.ok() ? text_of(*got.value) : got.text;
}

} // namespace

TEST_CASE("changed() tells a card that is there at the start, and each that is put in, once") {
  card one = made("one\n"), two = made("two\n");
  rig r;
  r.put(one);
  greeter who(r);
  CHECK_EQ(who.told, 0u); // it may still slide in
  r.go(300);
  CHECK_EQ(who.told, 1u);
  r.go(5000);
  CHECK_EQ(who.told, 1u);
  r.pull();
  r.go(5000);
  CHECK_EQ(who.told, 1u);
  r.put(two);
  r.go(600);
  CHECK_EQ(who.told, 2u);
  r.put(one); // faster than it looks
  r.go(600);
  CHECK_EQ(who.told, 3u);
  CHECK_EQ(r.in.looks + r.in.reads, 0u); // nothing was asked of a card
}

TEST_CASE("the same card counts again after it was seen to be out, whatever number it has") {
  card one = made("one\n");
  rig r;
  r.put(one);
  const auto number = r.in.sign;
  greeter who(r);
  r.go(600);
  REQUIRE(who.told == 1);
  r.pull();
  r.go(300);
  r.put(one);
  r.in.sign = number;
  r.go(600);
  CHECK_EQ(who.told, 2u);
}

TEST_CASE("a card whose contacts bounce is told once, when it rests") {
  card one = made("one\n");
  rig r;
  greeter who(r);
  for (int i = 0; i < 20; ++i) {
    r.put(one);
    r.go(200);
    CHECK_EQ(who.told, 0u);
  }
  r.go(600);
  CHECK_EQ(who.told, 1u);
}

TEST_CASE("changed() ends at once when it is asked to stop, before and while it waits") {
  rig r;
  greeter who(r);
  r.go(100);
  CHECK(!who.done);
  who.stop.request_cancel();
  r.go(0);
  CHECK(who.done);
  CHECK(who.stopped);
  greeter late(r);
  late.stop.request_cancel();
  r.go(0);
  CHECK(late.stopped);
  CHECK_EQ(late.told, 0u);
}

TEST_CASE("a drive that is destroyed while changed() waits says so, and not after its end") {
  for (const bool waits : {false, true}) {
    const auto [died, text] = vtr::testing::panics_with([&] {
      io::cancel_source stop;
      outcome<bool> out;
      bool done = false;
      auto r = std::make_unique<rig>();
      (void)start_detached(watch(r->on.changed(stop.token()), out, done));
      r->go(1000);
      if (!waits)
        stop.request_cancel();
      r->go(1000);
      std::fprintf(stderr, "ended: %d\n", done);
      r.reset();
    });
    CHECK(text.contains(waits ? "ended: 0" : "ended: 1"));
    CHECK_EQ(died, waits);
    CHECK_EQ(text.contains("a drive was destroyed while changed() waits"), waits);
  }
}

TEST_CASE("changed() in a slot without the wire throws no_card_detect") {
  rig r;
  r.in.sign.reset();
  greeter who(r);
  CHECK(who.done);
  CHECK(who.end.is(drive_error::no_card_detect));
  CHECK(who.end.kind == thrown::invalid_argument);
}

TEST_CASE("a card that cannot be used is told once, and its calls say why") {
  card empty(4096);
  rig r;
  r.put(empty);
  greeter who(r);
  std::string said;
  static constexpr auto asks = [](rig& on, std::string& why) -> task<void> {
    try {
      (void)co_await on.on.free_bytes();
    } catch (const vtr::failure& e) {
      why += e.what();
    }
  };
  who.greet = [&] { return asks(r, said); };
  r.go(5000);
  CHECK_EQ(who.told, 1u);
  CHECK(said == describe(drive_error::nothing_known));
}

TEST_CASE("changed() has no turn: another coroutine writes while it waits") {
  card one = made("one\n");
  rig r;
  r.put(one);
  greeter who(r);
  r.go(100);
  CHECK(r.call(r.on.append(ours, "more\n")).ok());
  CHECK_EQ(who.told, 0u);
  r.go(600);
  CHECK_EQ(who.told, 1u); // what others do on the card does not count as a greeting
  CHECK(loaded(one, ours) == "one\nmore\n");
}

TEST_CASE("a drive that is held open goes on with the card that changed() told") {
  for (const bool read_only : {false, true}) {
    card one = made("one\n"), two = made("two\n");
    rig r;
    r.put(one);
    greeter who(r);
    r.go(600);
    REQUIRE(r.call(r.on.open({.read_only = read_only})).ok());
    CHECK(log_of(r) == "one\n");
    const std::vector<std::byte> left = one.bytes();
    r.pull();
    r.go(600);
    r.put(two);
    r.go(600);
    REQUIRE(who.told == 2);
    CHECK(r.on.is_open());
    CHECK(log_of(r) == "two\n"); // no failure in between
    CHECK(r.on.is_open());
    if (read_only) {
      CHECK(r.call(r.on.append(ours, "x")).is(kit::error::read_only));
    } else {
      CHECK(r.call(r.on.append(ours, "more\n")).ok());
      CHECK(r.on.is_open());
      REQUIRE(r.call(r.on.close()).ok());
      CHECK(loaded(two, ours) == "two\nmore\n");
    }
    CHECK(one.bytes() == left);
  }
}

TEST_CASE("after another card was told, open(), close() and repair() leave the old volume be") {
  enum class next { open, close, repair, format };
  for (const next what : {next::open, next::close, next::repair, next::format}) {
    card one = made("one\n"), two = made("two\n");
    rig r;
    r.put(one);
    greeter who(r);
    r.go(600);
    REQUIRE(r.call(r.on.open()).ok());
    REQUIRE(r.call(r.on.append(ours, "x\n")).ok()); // the volume is marked as in use
    r.put(two);
    r.go(600);
    REQUIRE(who.told == 2);
    const std::vector<std::byte> before = two.bytes();
    switch (what) {
    case next::open:
      CHECK(r.call(r.on.open()).ok());
      CHECK(r.on.is_open());
      CHECK(log_of(r) == "two\n");
      break;
    case next::close:
      CHECK(r.call(r.on.close()).ok());
      CHECK(!r.on.is_open());
      CHECK(two.bytes() == before);
      break;
    case next::repair:
      CHECK(r.call(r.on.repair()).ok());
      CHECK(r.on.last_repair().has_value());
      CHECK(r.on.is_open()); // as before
      CHECK(log_of(r) == "two\n");
      break;
    case next::format:
      CHECK(r.call(r.on.erase_and_format()).ok());
      CHECK(r.on.is_open());
      CHECK(log_of(r) == "");
      break;
    }
  }
}

TEST_CASE("a drive that was opened on the new card already is not opened again") {
  card one = made("one\n"), two = made("two\n");
  rig r;
  r.put(one);
  greeter who(r);
  r.go(600);
  r.put(two);
  REQUIRE(r.call(r.on.open()).ok()); // before changed() has looked
  const unsigned reads = r.in.reads;
  r.go(600);
  REQUIRE(who.told == 2);
  REQUIRE(r.call(r.on.open()).ok());
  CHECK_EQ(r.in.reads, reads);
}

TEST_CASE("a held drive whose next card cannot be used is closed, and takes the one after it") {
  card one = made("one\n"), empty(4096), three = made("three\n");
  rig r;
  r.put(one);
  greeter who(r);
  r.go(600);
  REQUIRE(r.call(r.on.open()).ok());
  r.put(empty);
  r.go(600);
  CHECK(r.call(r.on.open()).is(drive_error::nothing_known)); // though it is open, on the old one
  CHECK(!r.on.is_open());
  CHECK(log_of(r) == describe(drive_error::nothing_known));
  r.put(three);
  r.go(600);
  CHECK(log_of(r) == "three\n");
}
