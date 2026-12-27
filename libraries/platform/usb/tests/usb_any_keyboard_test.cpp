// usb::any_keyboard and usb::any_scanner over the simulated controller, behind a hub: keys and
// lines without anything beside them, and each way in which a line could come out wrong: two
// scanners at once, one that is pulled out, lost reports, a line that is too long, queues that are
// full.
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/any_keyboard.hpp>
#include <vtr/usb/any_scanner.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

using namespace vtr;
using usb::testing::hub_model;
using usb::testing::keyboard_model;

namespace {

using time::milliseconds;
using time::seconds;

constexpr std::uint8_t key_a = 0x04, key_1 = 0x1e, key_0 = 0x27, enter = 0x28, escape = 0x29,
                       backspace = 0x2a, f1 = 0x3a, num_lock = 0x53, pad_enter = 0x58, pad_1 = 0x59,
                       pad_0 = 0x62;
constexpr std::uint8_t left_control = 0x01, left_shift = 0x02, left_alt = 0x04;

// The simulated controller, which can stop.
struct host : usb::testing::sim_host {
  bool on = true;
  [[nodiscard]] bool ready() const noexcept { return on; }
};

std::uint8_t key_of(char c) {
  if (c == '0')
    return key_0;
  if (c >= '1' && c <= '9')
    return static_cast<std::uint8_t>(key_1 + (c - '1'));
  return c == '\n' ? enter : static_cast<std::uint8_t>(key_a + (c - 'a'));
}
// Types digits, small letters and Enters.
void type(keyboard_model& on, std::string_view what) {
  for (const char c : what)
    on.type(key_of(c));
}

// A hub with two keyboards or scanners, and a program's loop.
template <class Part>
struct bench_of {
  bench_of() {
    hub.plug(1, &first);
    hub.plug(3, &second);
    port.attach(&hub);
  }
  sim::world world{};
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  host port;
  hub_model hub{4};
  keyboard_model first, second;
  fixed_buffer_pool<2048, 8> buffers{};
  Part part{port, time, buffers};
  std::array<char, 40> room{};

  // Runs `work` once both are met and have settled, and closes.
  void run(task<void> work) {
    world.after(seconds(900), [] { vtr::panic("a wait of this test never ended"); });
    exec::run(time, whole(std::move(work)), world, port);
    CHECK_EQ(part.count(), 0u);
    CHECK_EQ(buffers.available(), 8u);
    port.shutdown();
  }
  task<void> whole(task<void> work) {
    part.start();
    co_await sleep(seconds(5));
    co_await std::move(work);
    co_await part.close();
  }
  task<void> sleep(time::duration t) { co_await io::pause_until(time, time.now() + t, {}); }
  // The next line within a time in which everything that was typed has come.
  task<std::string> line(time::duration within = seconds(20)) {
    io::cancel_source stop;
    typename exec::executor::deadline end(time, stop, time.now() + within);
    const auto got = co_await part.read_line(room, stop.token());
    co_return got ? std::string(*got) : "(none)";
  }
};
using keys_bench = bench_of<usb::any_keyboard<host, exec::executor>>;
using scan_bench = bench_of<usb::any_scanner<host, exec::executor>>;

const usb::socket at_first{{1, 1}}, at_second{{1, 3}};

} // namespace

TEST_CASE("usb any_keyboard: the keys of every keyboard, with nothing beside it") {
  keys_bench b;
  b.run([](keys_bench& on) -> task<void> {
    CHECK_EQ(on.part.count(), 2u);
    type(on.first, "a");
    const usb::key first = co_await on.part.pressed();
    CHECK_EQ(first.ascii, 'a');
    CHECK(first.at == at_first);
    type(on.second, "b");
    const auto second = co_await on.part.pressed(io::cancel_token{});
    REQUIRE(second.has_value());
    CHECK_EQ(second->ascii, 'b');
    CHECK(second->at == at_second);
    io::cancel_source stop;
    typename exec::executor::deadline end(on.time, stop, on.time.now() + seconds(1));
    const auto none = co_await on.part.pressed(stop.token());
    CHECK(!none.has_value());
  }(b));
}

TEST_CASE(
    "usb any_keyboard: a wait before start(), and one that close() ends, are told as closed") {
  keys_bench b;
  b.run([](keys_bench& on) -> task<void> {
    co_await on.part.close();
    CHECK_EQ(on.part.count(), 0u);
    std::optional<errc> why;
    try {
      (void)co_await on.part.pressed();
    } catch (const vtr::state_conflict& e) {
      why = e.code();
    }
    CHECK(why == errc::closed);
  }(b));
  keys_bench other;
  other.run([](keys_bench& on) -> task<void> {
    std::optional<errc> why;
    start_detached([](keys_bench& of, std::optional<errc>& out) -> task<void> {
      try {
        (void)co_await of.part.pressed();
      } catch (const vtr::state_conflict& e) {
        out = e.code();
      }
    }(on, why));
    co_await on.sleep(seconds(1));
    CHECK(!why);
    co_await on.part.close();
    co_await on.sleep(milliseconds(1));
    CHECK(why == errc::closed);
  }(other));
}

TEST_CASE("usb any_keyboard: it starts again after a stop of its controller, and after close()") {
  keys_bench b;
  b.run([](keys_bench& on) -> task<void> {
    for (int round = 0; round < 10; ++round) { // more often than there are buffers
      if (round % 2 == 0) {
        co_await on.part.close();
      } else {
        on.port.on = false;
        on.port.detach();
        co_await on.sleep(seconds(1));
        on.port.on = true;
      }
      on.port.attach(&on.hub);
      on.part.start();
      on.part.start(); // nothing
      co_await on.sleep(seconds(5));
      CHECK_EQ(on.part.count(), 2u);
      type(on.first, "a");
      const usb::key key = co_await on.part.pressed();
      CHECK_EQ(key.ascii, 'a');
    }
  }(b));
}

TEST_CASE("usb any_keyboard: a start without memory or a buffer throws, and works later") {
  keys_bench b;
  const auto start = [&b] {
    try {
      b.part.start();
    } catch (const vtr::out_of_space& e) {
      return e.code() == errc::no_buffer_space || e.code() == errc::no_space;
    }
    return false;
  };
  {
    const refused_frames::emptied_pool none;
    CHECK(start());
  }
  {
    std::vector<lease> taken;
    while (b.buffers.available() != 0)
      taken.push_back(b.buffers.try_acquire());
    CHECK(start());
  }
  b.run([](keys_bench& on) -> task<void> {
    type(on.first, "a");
    const usb::key key = co_await on.part.pressed();
    CHECK_EQ(key.ascii, 'a');
  }(b));
}

TEST_CASE("usb any_keyboard: a second task that waits panics") {
  const auto [ended, why] = vtr::testing::panics_with([] {
    keys_bench b;
    b.run([](keys_bench& on) -> task<void> {
      start_detached([](keys_bench& of) -> task<void> { (void)co_await of.part.pressed(); }(on));
      (void)co_await on.part.pressed();
    }(b));
  });
  CHECK(ended);
  CHECK(why.contains("two tasks wait"));
}

TEST_CASE("usb any_scanner: whole lines, one after the other, also those from before the call") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "4006381333931\n12\n");
    const auto first = co_await on.part.read_line(on.room);
    CHECK_EQ(std::string(first), "4006381333931");
    const auto second = co_await on.part.read_line(on.room);
    CHECK_EQ(std::string(second), "12");
    type(on.first, "ab"); // half a line, before the call
    co_await on.sleep(seconds(1));
    std::string got = co_await on.line();
    CHECK_EQ(got, "(none)");
    type(on.first, "c\n");
    got = co_await on.line();
    CHECK_EQ(got, "abc");
    type(on.first, "\n\n7\n"); // an Enter alone is nothing
    got = co_await on.line();
    CHECK_EQ(got, "7");
    CHECK_EQ(on.part.stats().lines, 4u);
    CHECK_EQ(on.part.stats().dropped(), 0u);
  }(b));
}

TEST_CASE("usb any_scanner: two scanners that type at once never mix their lines") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    for (int round = 0; round < 20; ++round) {
      type(on.first, "1111111\n");
      type(on.second, "222222222\n");
      const std::string first = co_await on.line();
      const std::string second = co_await on.line();
      CHECK_EQ(first, "1111111");
      CHECK_EQ(second, "222222222");
    }
  }(b));
}

TEST_CASE("usb any_scanner: one that is pulled out takes its half line with it") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    for (int round = 0; round < 12; ++round) { // more often than there are buffers
      const auto before = on.part.stats().damaged;
      type(on.first, "123");
      co_await on.sleep(seconds(1));
      on.hub.unplug(1);
      co_await on.sleep(seconds(1));
      CHECK_EQ(on.part.stats().damaged, before + 1);
      on.hub.plug(1, &on.first);
      type(on.first, "456\n789\n"); // it goes on where it was
      const std::string got = co_await on.line();
      CHECK_EQ(got, "789");
      CHECK_EQ(on.part.stats().damaged, before + 2);
      on.hub.unplug(1);
      co_await on.sleep(seconds(1));
      on.hub.plug(1, &on.first);
      co_await on.sleep(seconds(5)); // whoever begins later begins a number
      type(on.first, "42\n");
      const std::string later = co_await on.line();
      CHECK_EQ(later, "42");
      CHECK_EQ(on.part.stats().damaged, before + 2);
    }
  }(b));
}

TEST_CASE("usb any_scanner: a line in which something is lost or unclear is dropped whole") {
  struct row {
    const char* what;
    void (*types)(keyboard_model&);
  };
  const row rows[] = {
      {"a short report", [](keyboard_model& k) { k.reports.emplace_back(4, std::byte{0}); }},
      {"too many keys at once", [](keyboard_model& k) { k.press(0, {1, 1, 1, 1, 1, 1}); }},
      {"a key without a character", [](keyboard_model& k) { k.type(f1); }},
      {"Escape", [](keyboard_model& k) { k.type(escape); }},
      {"a key with Control",
       [](keyboard_model& k) {
         k.press(left_control, {key_a});
         k.press(0, {});
       }},
      {"a character by its number",
       [](keyboard_model& k) {
         k.press(left_alt, {});
         k.press(left_alt, {pad_0});
         k.press(left_alt, {});
         k.press(0, {});
       }},
      {"two keys in one report",
       [](keyboard_model& k) {
         k.press(0, {key_1, key_a});
         k.press(0, {});
       }},
  };
  for (const row& r : rows) {
    scan_bench b;
    b.run([](scan_bench& on, const row& of) -> task<void> {
      type(on.first, "12");
      of.types(on.first);
      type(on.first, "34\n56\n");
      const std::string got = co_await on.line();
      if (got != "56")
        std::fprintf(stderr, "  %s: %s\n", of.what, got.c_str());
      CHECK_EQ(got, "56");
      CHECK_EQ(on.part.stats().damaged, 1u);
      CHECK_EQ(on.part.stats().lines, 1u);
    }(b, r));
  }
}

TEST_CASE("usb any_scanner: an Enter in one report with a digit gives neither line") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12");
    on.first.press(0, {enter, key_1}); // which came first?
    on.first.press(0, {});
    type(on.first, "34\n56\n");
    const std::string got = co_await on.line();
    CHECK_EQ(got, "56");
    CHECK_EQ(on.part.stats().damaged, 2u);
  }(b));
}

TEST_CASE("usb any_scanner: Backspace, a number pad, capitals, and locks that change nothing") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    on.first.type(backspace); // nothing to take back
    type(on.first, "129");
    on.first.type(backspace);
    type(on.first, "3\n");
    std::string got = co_await on.line();
    CHECK_EQ(got, "123");
    on.first.type(num_lock);
    on.first.type(pad_1);
    on.first.type(pad_0);
    on.first.type(pad_enter);
    got = co_await on.line();
    CHECK_EQ(got, "10");
    on.first.press(left_shift, {});
    on.first.press(left_shift, {key_a});
    on.first.press(left_shift, {});
    on.first.press(0, {});
    type(on.first, "b\n");
    got = co_await on.line();
    CHECK_EQ(got, "Ab");
    CHECK_EQ(on.part.stats().dropped(), 0u);
  }(b));
}

TEST_CASE("usb any_scanner: a line that is too long is dropped to its Enter, and counted") {
  constexpr std::size_t most = usb::typed_lines::most_characters;
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first,
         std::string(on.room.size() + 1, '1') + "\n" + std::string(on.room.size(), '2') + "\n");
    std::string got = co_await on.line();
    CHECK_EQ(got, std::string(on.room.size(), '2'));
    CHECK_EQ(on.part.stats().too_long, 1u);
    type(on.first, std::string(most + 1, '3') + "\n45\n");
    got = co_await on.line();
    CHECK_EQ(got, "45");
    CHECK_EQ(on.part.stats().too_long, 2u);
    std::array<char, 2 * most> large{}; // the reader's room is not what cuts these
    type(on.first, std::string(most + 1, '5') + "\n" + std::string(most, '6') + "\n");
    const auto whole = co_await on.part.read_line(large);
    CHECK_EQ(std::string(whole), std::string(most, '6'));
    CHECK_EQ(on.part.stats().too_long, 3u);
  }(b));
}

TEST_CASE("usb any_scanner: lines that nobody reads are dropped whole when the queue is full") {
  constexpr std::size_t length = 7, fit = usb::typed_lines::room / (length + 1);
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    const auto number = [](std::size_t n) { return std::to_string(1'000'000 + n); };
    for (std::size_t n = 0; n < fit + 5; ++n)
      type(on.first, number(n) + "\n");
    co_await on.sleep(seconds(60));
    CHECK_EQ(on.part.stats().no_room, 5u);
    for (std::size_t n = 0; n < fit; ++n) {
      const std::string got = co_await on.line();
      CHECK_EQ(got, number(n));
    }
    type(on.second, "99\n"); // the queue goes round
    const std::string after = co_await on.line();
    CHECK_EQ(after, "99");
  }(b));
}

TEST_CASE("usb any_scanner: a line that fits exactly waits, one whose Enter does not is dropped") {
  static constexpr std::size_t half = usb::typed_lines::most_characters - 1; // 128 with its Enter
  static constexpr std::size_t fit = usb::typed_lines::room / (half + 1);
  static_assert(usb::typed_lines::room % (half + 1) == 0);
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    for (std::size_t n = 0; n + 1 < fit; ++n)
      type(on.first, std::string(half, '1') + "\n");
    type(on.first, std::string(half + 1, '2') + "\n"); // one too many
    type(on.first, std::string(half, '3') + "\n");
    co_await on.sleep(seconds(60));
    CHECK_EQ(on.part.stats().no_room, 1u);
    CHECK_EQ(on.part.stats().lines, fit);
    std::array<char, half + 1> large{};
    std::string last;
    for (std::size_t n = 0; n < fit; ++n)
      last = std::string(co_await on.part.read_line(large));
    CHECK_EQ(last, std::string(half, '3'));
  }(b));
}

TEST_CASE("usb any_scanner: forget() leaves only what is typed from then on") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12\n");
    co_await on.sleep(seconds(1));
    on.part.forget();
    type(on.first, "34\n");
    const std::string got = co_await on.line();
    CHECK_EQ(got, "34");
  }(b));
}

TEST_CASE("usb any_scanner: what is typed into its start is no line, the next one is") {
  scan_bench b;
  type(b.first, "456\n789\n"); // it was typing when the program began
  b.run([](scan_bench& on) -> task<void> {
    const std::string got = co_await on.line();
    CHECK_EQ(got, "789");
    CHECK_EQ(on.part.stats().damaged, 1u);
  }(b));
}
