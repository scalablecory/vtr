// The paced console on the drain, over a model of a UART's transmitter and a clock the test
// moves: it sends what the FIFO takes and leaves the core while it is full, ends lines in
// CR LF, renders a long line in windows, sends a line a synchronous write ended again from
// its start, and cuts a line (counted, then a notice) when the FIFO never drains, when
// synchronous writes end it more than line_restarts times, or when the drain stops.
#include "log_fixture.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/log/drain.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/paced.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using log_tests::manual_clock;

namespace {

// A UART's transmitter as the image's serial console has it (hal/x86_64's write_some on a
// 16550A): while the FIFO is empty it takes up to `depth` bytes, then nothing until
// `fifo_drain` has passed on the clock; `stuck` keeps it full. `print` is the console's
// synchronous write: it ends an unfinished line with CR LF first.
struct uart_model {
  explicit uart_model(manual_clock* c) : clock(c) {}
  manual_clock* clock;
  std::size_t depth = 16;
  bool stuck = false;
  bool instant = false;             // takes everything at once
  std::int64_t drains_per_fifo = 1; // fifo_drain times a full FIFO takes to empty
  std::string sent;
  bool open = false;       // a line write_some began has not ended
  time::instant free_at{}; // when the FIFO is empty again
  std::size_t calls = 0;   // write_some calls
  void print(std::string_view text) {
    if (open)
      sent += "\r\n";
    open = false;
    sent += text;
  }
};

struct uart_port {
  static constexpr time::duration fifo_drain = time::microseconds(1389);
  uart_model* model;
  std::size_t write_some(std::string_view s) noexcept {
    ++model->calls;
    if (model->stuck || model->clock->at < model->free_at || s.empty())
      return 0;
    const std::size_t n = s.size() < model->depth || model->instant ? s.size() : model->depth;
    model->sent.append(s.substr(0, n));
    model->open = s[n - 1] != '\n';
    if (!model->instant)
      model->free_at = model->clock->at + fifo_drain * model->drains_per_fifo;
    return n;
  }
  bool line_unfinished() noexcept { return model->open; }
};
static_assert(log::paced_port<uart_port>);

using paced = log::paced_console<uart_port, exec::executor>;
using paced_logger = log::logger<log::config, log::sinks<paced>>;

// Runs ready tasks and due timers until nothing is left to do now. Bounded, so a spin
// fails the test instead of hanging it.
void settle(exec::executor& ex) {
  for (int i = 0; i < 1000; ++i) {
    std::size_t n = ex.fire_timers();
    n += ex.run_ready(1);
    if (n == 0 && !ex.has_ready())
      return;
  }
  const bool settled = false; // still busy after 1000 steps: a spin
  CHECK(settled);
}

struct fixture {
  manual_clock clock;
  uart_model uart{&clock};
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  paced_logger lg{time::clock_ref(clock),
                  log::sinks<paced>(paced(uart_port{&uart}, ex, {.colors = false}))};
  fixture() { ex.spawn(log::drain(lg, ex, stop.token()), "drain"); }
  ~fixture() {
    stop.request_cancel();
    settle(ex);
  }
  paced& sink() { return lg.sinks().get<0>(); }
  // The UART takes everything at once from now on, and the clock reads 0 again (no timer
  // is armed), so the next line's stamp is +0.000.
  void instant() {
    uart.stuck = false;
    uart.instant = true;
    clock.at = {};
  }
  // Settles, then moves the clock to each timer in turn until none is armed or `steps`
  // were taken; returns the steps.
  int run(int steps = 1000) {
    int taken = 0;
    for (settle(ex); taken < steps && ex.next_timer() != time::instant::max(); ++taken) {
      clock.at = ex.next_timer();
      settle(ex);
    }
    return taken;
  }
};

constexpr std::string_view hello_line = "+0.000 I app  hello from the drain's core\r\n";

} // namespace

TEST_CASE("log paced: a line the FIFO takes at once goes out whole, ending in CR LF") {
  fixture f;
  f.instant();
  f.lg.info<log::cat::app, "hello from the drain's core">();
  settle(f.ex);
  CHECK_EQ(f.uart.sent, std::string(hello_line));
  CHECK(f.ex.next_timer() == time::instant::max()); // no pause
  CHECK(!f.uart.open);
}

TEST_CASE("log paced: a full FIFO suspends the send a drain time, the core free meanwhile") {
  fixture f;
  f.lg.info<log::cat::app, "hello from the drain's core">();
  settle(f.ex);
  CHECK_EQ(f.uart.sent, std::string(hello_line.substr(0, 16))); // one FIFO's worth
  CHECK(!f.ex.has_ready());                                     // nothing holds the core
  CHECK(f.ex.next_timer() == time::instant{} + uart_port::fifo_drain);
  const int pauses = f.run();
  CHECK_EQ(f.uart.sent, std::string(hello_line));
  CHECK_EQ(pauses, static_cast<int>((hello_line.size() + 15) / 16 - 1));
  CHECK_EQ(f.sink().cut_lines(), 0u);
}

TEST_CASE("log paced: a FIFO that never drains cuts the line after stall_drains drain times") {
  fixture f;
  f.lg.info<log::cat::app, "hello from the drain's core">();
  settle(f.ex); // the first 16 bytes went out
  f.uart.stuck = true;
  const int pauses = f.run();
  CHECK_EQ(pauses, static_cast<int>(log::stall_drains));
  CHECK_EQ(f.sink().cut_lines(), 1u);
  CHECK_EQ(f.uart.sent, std::string(hello_line.substr(0, 16)));
  // The next line starts on a line of its own, after the notice.
  f.instant();
  f.lg.info<log::cat::app, "hello from the drain's core">();
  f.run();
  CHECK_EQ(f.uart.sent, std::string(hello_line.substr(0, 16)) +
                            "\r\nlog: 1 console line cut short\r\n" + std::string(hello_line));
}

TEST_CASE("log paced: the notice counts every line cut since the last one") {
  fixture f;
  f.uart.stuck = true;
  f.lg.info<log::cat::app, "one">();
  f.run();
  f.lg.info<log::cat::app, "two">();
  f.run();
  CHECK_EQ(f.sink().cut_lines(), 2u);
  CHECK(f.uart.sent.empty());
  f.instant();
  f.lg.info<log::cat::app, "three">();
  f.run();
  CHECK_EQ(f.uart.sent, std::string("log: 2 console lines cut short\r\n+0.000 I app  three\r\n"));
  f.lg.info<log::cat::app, "four">();
  f.run();
  CHECK(f.uart.sent.ends_with("cut short\r\n+0.000 I app  three\r\n+0.000 I app  four\r\n"));
}

TEST_CASE("log paced: a synchronous write during a line ends it; the line goes out again whole "
          "after it") {
  fixture f;
  f.lg.info<log::cat::app, "hello from the drain's core">();
  settle(f.ex); // 16 bytes out, the send paused
  f.uart.print("IPv6 address fd00::1\n");
  f.run();
  CHECK_EQ(f.sink().cut_lines(), 0u);
  CHECK_EQ(f.uart.sent, std::string(hello_line.substr(0, 16)) + "\r\nIPv6 address fd00::1\n" +
                            std::string(hello_line));
  CHECK(!f.uart.open);
}

TEST_CASE("log paced: a line longer than the window that a synchronous write ends in its "
          "second window goes out again from its start") {
  fixture f;
  f.uart.depth = log::console_chunk; // the first window in one write
  f.lg.info<log::cat::app, "a long line: 0123456789 0123456789 0123456789 0123456789 0123456789 "
                           "0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 "
                           "0123456789 0123456789 end">();
  settle(f.ex); // the first window
  f.uart.depth = 16;
  f.clock.at = f.ex.next_timer();
  settle(f.ex); // a FIFO's worth of the second
  const std::string fragment = f.uart.sent;
  CHECK(fragment.size() > log::console_chunk);
  f.uart.print("print\n");
  f.uart.depth = 1000; // the rest at once
  f.run();
  CHECK_EQ(f.sink().cut_lines(), 0u);
  CHECK(f.uart.sent.starts_with(fragment + "\r\nprint\n+0.000 I app  a long line: 0123456789 "));
  CHECK(f.uart.sent.ends_with(" end\r\n"));
}

TEST_CASE("log paced: synchronous writes that end a line more than line_restarts times cut it") {
  fixture f;
  f.lg.info<log::cat::app, "hello from the drain's core">();
  std::string want;
  for (unsigned i = 0; i <= log::line_restarts; ++i) {
    settle(f.ex); // the line's first 16 bytes out, again
    f.uart.print("print\n");
    want += std::string(hello_line.substr(0, 16)) + "\r\nprint\n";
    f.clock.at = f.ex.next_timer(); // the FIFO is empty again
  }
  f.run();
  CHECK_EQ(f.sink().cut_lines(), 1u);
  CHECK_EQ(f.uart.sent, want);
  f.instant();
  f.lg.info<log::cat::app, "after">();
  f.run();
  CHECK_EQ(f.uart.sent, want + "log: 1 console line cut short\r\n+0.000 I app  after\r\n");
}

TEST_CASE("log paced: a synchronous write when only the line's end was left does not send it "
          "again") {
  fixture f;
  f.uart.depth = hello_line.size() - 2; // all but CR LF
  f.lg.info<log::cat::app, "hello from the drain's core">();
  settle(f.ex);
  f.uart.print("print\n");
  f.run();
  CHECK_EQ(f.sink().cut_lines(), 0u);
  CHECK_EQ(f.uart.sent, std::string(hello_line.substr(0, hello_line.size() - 2)) + "\r\nprint\n");
}

TEST_CASE("log paced: a line longer than the window goes out whole") {
  fixture f;
  f.instant();
  constexpr std::string_view text =
      "a long line: 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 "
      "0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 end";
  static_assert(text.size() > log::console_chunk);
  f.lg.info<log::cat::app, "a long line: 0123456789 0123456789 0123456789 0123456789 0123456789 "
                           "0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 "
                           "0123456789 0123456789 end">();
  f.run();
  CHECK_EQ(f.uart.sent, "+0.000 I app  " + std::string(text) + "\r\n");
  CHECK_EQ(f.uart.calls, 2u); // two windows
}

TEST_CASE("log paced: stop during a pause ends the send and counts the line cut") {
  fixture f;
  f.lg.info<log::cat::app, "hello from the drain's core">();
  settle(f.ex);
  f.stop.request_cancel();
  settle(f.ex);
  CHECK_EQ(f.sink().cut_lines(), 1u);
  CHECK_EQ(f.uart.sent, std::string(hello_line.substr(0, 16)));
  CHECK_EQ(f.uart.calls, 1u); // not asked again after the stop
  CHECK_EQ(f.ex.stats().live_tasks, 0u);
}

TEST_CASE("log paced: lines logged before the wall clock was set print as logged, though "
          "the change came during their send") {
  fixture f;
  f.lg.info<log::cat::app, "hello from the drain's core">();
  f.lg.info<log::cat::app, "hello from the drain's core">();
  settle(f.ex); // the first line's first FIFO's worth; the second waits in the ring
  CHECK_EQ(f.uart.sent, std::string(hello_line.substr(0, 16)));
  f.sink().set_utc_offset(time::seconds(12 * 3600), time::instant{} + time::microseconds(1));
  f.run();
  CHECK_EQ(f.uart.sent, std::string(hello_line) + std::string(hello_line));
  // A line logged after the change shows UTC.
  f.uart.sent.clear();
  f.lg.info<log::cat::app, "set">();
  f.run();
  CHECK(f.uart.sent.starts_with("12:00:00.0"));
  CHECK(f.uart.sent.ends_with(" I app  set\r\n"));
}

TEST_CASE("log paced: a UART slower than fifo_drain is not cut while it takes bytes") {
  fixture f;
  f.uart.drains_per_fifo = 2; // half the rate: every other look finds the FIFO full
  f.lg.info<log::cat::app, "a long line: 0123456789 0123456789 0123456789 0123456789 0123456789 "
                           "0123456789 0123456789 0123456789 0123456789 0123456789 end">();
  f.run();
  CHECK_EQ(f.sink().cut_lines(), 0u);
  CHECK(f.uart.sent.ends_with(" end\r\n"));
}

namespace {
// What a paced console of type `Paced`, moved before its first send, puts on the UART for
// one line.
template <class Paced>
std::string sent_by_moved() {
  manual_clock clock;
  uart_model uart{&clock};
  uart.instant = true;
  exec::executor ex{time::clock_ref(clock)};
  // A record to send, kept by a recording sink.
  log::logger<log::config, log::sinks<log::recording_sink<1>>> recorder{
      time::clock_ref(clock), log::sinks<log::recording_sink<1>>(log::recording_sink<1>{})};
  recorder.info<log::cat::app, "hello from the drain's core">();
  recorder.drain_some(1);
  const log::record& rec = recorder.sinks().get<0>()[0];
  Paced first(uart_port{&uart}, ex, {.colors = false});
  Paced moved(static_cast<Paced&&>(first)); // `first` stays alive: its window is not used
  io::cancel_source stop;
  ex.spawn(moved.send(rec, stop.token()), "send");
  settle(ex);
  return uart.sent;
}
} // namespace

TEST_CASE("log paced: a moved sink renders into its own window") {
  CHECK_EQ(sent_by_moved<paced>(), std::string(hello_line));
}

TEST_CASE("log paced: through a text_target, a moved sink renders into its own window") {
  using shared = log::paced_console<uart_port, exec::executor, false, log::text_target>;
  CHECK_EQ(sent_by_moved<shared>(), std::string(hello_line));
}

TEST_CASE("log paced: it prints nothing for a status or an aside, as its console, and a "
          "line for the rest") {
  manual_clock clock;
  using rec_logger = log::logger<log::config, log::sinks<log::recording_sink<8>>>;
  rec_logger records{time::clock_ref(clock),
                     log::sinks<log::recording_sink<8>>(log::recording_sink<8>{})};
  auto request = records.start<log::cat::http, "GET /">();
  request.status<"streaming">();
  request.aside<"acked at {t}">(time::milliseconds(5));
  request.done<"200">();
  records.drain_some(8);
  const auto& seen = records.sinks().get<0>();
  REQUIRE(seen.size() == 4);
  fixture f;
  CHECK(f.sink().prints(seen[0]));
  CHECK(!f.sink().prints(seen[1]));
  CHECK(!f.sink().prints(seen[2]));
  CHECK(f.sink().prints(seen[3]));
  exec::executor ex{time::clock_ref(clock)};
  uart_model uart{&clock};
  const paced feed(uart_port{&uart}, ex, {.colors = false, .asides = true});
  CHECK(feed.prints(seen[2]));
  CHECK(!feed.prints(seen[1]));
}
