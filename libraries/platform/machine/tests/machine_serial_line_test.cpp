// The serial line on a modelled UART: room for one character, sent at a baud rate, and a far
// end that stops taking them. The model's clock moves only when the line looks at it or
// pauses, so each wait has an exact length.
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/machine/serial_line.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

constexpr std::uint64_t ticks_a_second = 3'000'000'000;
constexpr std::uint64_t stall = ticks_a_second / 10;

struct uart_model {
  std::string wire;          // what the far end took
  std::uint64_t now = 0;     // in ticks
  std::uint64_t each = 0;    // ticks to send one character; 0: at once
  std::uint64_t idle_at = 0; // when the FIFO is empty
  std::uint64_t looks = 0;
  bool taken = true;             // false: the far end takes nothing
  std::uint64_t back_at = ~0ull; // the far end takes characters again from here on

  bool room() {
    ++looks;
    now += 3000; // a read of the port
    if (now >= back_at)
      taken = true;
    return taken && now >= idle_at;
  }
  void send(std::uint8_t c) {
    CHECK(taken && now >= idle_at); // never into a port without room
    wire.push_back(static_cast<char>(c));
    idle_at = now + each;
  }
};
struct model_port {
  uart_model* at = nullptr;
  bool room() noexcept { return at->room(); }
  void send(std::uint8_t c) noexcept { at->send(c); }
  std::uint64_t ticks() noexcept { return at->now; }
  std::uint64_t stall_ticks() noexcept { return stall; }
  void pause() noexcept { at->now += 100; }
};
using line = machine::serial_line<model_port>;

void put(line& out, std::string_view text) {
  for (const char c : text)
    out.put(c);
}

} // namespace

TEST_CASE("serial: text goes out in order, with a carriage return before each newline") {
  uart_model uart;
  line out{model_port{&uart}};
  CHECK_EQ(out.begin(), 0u);
  put(out, "one\ntwo\n");
  CHECK(uart.wire == "one\r\ntwo\r\n");
  CHECK_EQ(uart.looks, 10u); // one for each character, and no wait
}

TEST_CASE("serial: a slow UART loses nothing, however long the text") {
  uart_model uart;
  uart.each = ticks_a_second / 9600 * 10; // 9,600 baud, ten bits a character
  line out{model_port{&uart}};
  const std::string text(4096, 'a'); // 4.3 s of it, where one stall is 0.1 s
  CHECK_EQ(out.begin(), 0u);
  put(out, text);
  CHECK(uart.wire == text);
  CHECK(uart.now > 40 * stall);
  CHECK_EQ(out.begin(), 0u);
}

TEST_CASE("serial: a far end that takes a little now and then holds one text for one wait") {
  uart_model uart;
  uart.each = stall / 5 * 2;
  line out{model_port{&uart}};
  CHECK_EQ(out.begin(), 0u);
  put(out, std::string(4096, 'a')); // 0.4 stalls each: the first at once, then two waits
  CHECK_EQ(uart.wire.size(), 3u);
  CHECK(uart.now >= stall);
  CHECK(uart.now < stall + stall / 16);
}

TEST_CASE("serial: each text has a wait of its own") {
  uart_model uart;
  uart.each = stall / 5 * 2;
  line out{model_port{&uart}};
  for (int i = 0; i < 20; ++i) {
    CHECK_EQ(out.begin(), 0u);
    put(out, "ab");
  }
  CHECK_EQ(uart.wire.size(), 40u);
}

TEST_CASE("serial: a port that takes nothing costs one wait, then one look for each text") {
  uart_model uart;
  line out{model_port{&uart}};
  put(out, "ab");
  uart.taken = false;
  const std::uint64_t from = uart.now;
  put(out, "cdefgh\n");
  CHECK(uart.now - from >= stall);
  CHECK(uart.now - from < stall + 10'000); // one wait, not one for each

  const std::uint64_t looks = uart.looks;
  for (int text = 0; text < 100; ++text) {
    CHECK_EQ(out.begin(), 0u);
    put(out, "a whole line of text\n");
  }
  CHECK_EQ(uart.looks - looks, 100u);
  CHECK(uart.wire == "ab");
}

TEST_CASE("serial: when the port takes text again, what was lost is counted once") {
  uart_model uart;
  line out{model_port{&uart}};
  uart.taken = false;
  put(out, "12345\n");
  CHECK_EQ(out.begin(), 0u);
  put(out, "6789");
  uart.taken = true;
  put(out, "0"); // in the middle of a text: the rest of a text that lost its start is lost
  CHECK(uart.wire.empty());
  CHECK_EQ(out.begin(), 11u);
  put(out, "back\n");
  CHECK(uart.wire == "back\r\n");
  CHECK_EQ(out.begin(), 0u);
  uart.taken = false;
  put(out, "ab"); // the next stall counts from nothing
  uart.taken = true;
  CHECK_EQ(out.begin(), 2u);
}

TEST_CASE("serial: a count that could not be told is told the next time") {
  uart_model uart;
  line out{model_port{&uart}};
  uart.taken = false;
  put(out, "lost");
  uart.taken = true;
  CHECK_EQ(out.begin(), 4u);
  uart.taken = false;
  put(out, "4 lost\n"); // the caller's report meets the next stall
  out.not_told(4);
  uart.taken = true;
  CHECK_EQ(out.begin(), 4u);
  put(out, "4 lost\n");
  out.not_told(4); // it was told: nothing to do
  CHECK_EQ(out.begin(), 0u);
  uart.taken = false;
  put(out, "x");
  uart.taken = true;
  CHECK_EQ(out.begin(), 1u);
}

TEST_CASE("serial: a panic waits for a stalled port once more, and is heard if it recovers") {
  uart_model uart;
  line out{model_port{&uart}};
  out.try_again(); // no stall: no look, no wait
  CHECK_EQ(uart.looks, 0u);
  uart.taken = false;
  put(out, "x");
  std::uint64_t from = uart.now;
  out.try_again();
  CHECK(uart.now - from >= stall);
  CHECK(uart.now - from < stall + 10'000);
  CHECK_EQ(out.begin(), 0u);

  from = uart.now;
  uart.back_at = uart.now + stall / 2; // the far end is back within the wait
  out.try_again();
  CHECK(uart.now - from < stall);
  CHECK_EQ(out.begin(), 1u);
  put(out, "panic");
  CHECK(uart.wire == "panic");
}
