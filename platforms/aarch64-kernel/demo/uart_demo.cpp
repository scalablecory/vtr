// The console PL011 as an interrupt-driven byte stream (hal/arm pl011_stream.hpp), its
// registers, interrupt and clock from the device tree: on raspi4b and virt the interrupt
// is a GIC SPI bound with bind_irq, on raspi3b a BCM2835 line.
// - Default: the UART loops its transmitter back to its receiver. 64 rounds of 16 bytes
//   go out and come back through the receive interrupt, then shutdown_write sends a BREAK
//   that the receiver reads as end of file. (QEMU's loopback puts each byte straight into
//   the receive FIFO without overrun checks, so a round stays under the FIFO's 32.) The
//   console shares the UART, so nothing is printed until the UART is back in console
//   mode; the looped bytes also appear on QEMU's serial output.
// - VTR_UART_INPUT: reads a line typed on the host (qemu_run.py --input) through the
//   receive interrupt and echoes it. On xlnx-zcu102 the console is the Cadence UART: its
//   receive interrupt is GIC SPI 21 bound with bind_irq, the line read with get().
// - VTR_UART_BULK: the host types a burst of 600 bytes that nobody reads until the
//   receive ring (512) is full; then 2000 bytes go out to the host in writes of 400,
//   each more than one send() call moves (256; QEMU's transmitter takes every byte at
//   once, so the FIFO never fills), so the transmit interrupt carries the rest of each;
//   then the whole burst is read, the receive interrupts back on as the ring empties
//   (P13B-1).
#include <cstring>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/cadence/uart.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace {
using namespace vtr;
using bus = regs::mmio_bus<>;
using port_t = arm::pl011::port<bus, platform::clock>;

#ifdef VTR_UART_INPUT
constexpr bool input_mode = true;
#else
constexpr bool input_mode = false;
#endif
#ifdef VTR_UART_BULK
constexpr bool bulk_mode = true;
#else
constexpr bool bulk_mode = false;
#endif
constexpr std::size_t burst_bytes = 601; // 600 typed, then the newline
constexpr int bulk_lines = 40;
constexpr std::size_t bulk_line = 50;
constexpr int lines_per_write = 8; // 400 bytes a write
std::size_t bulk_sent = 0;
bool ring_filled = false, all_sent = false;
constexpr unsigned uart_line = 3;
constexpr int rounds = 64;
constexpr std::size_t chunk = 16;

paged_buffer_pool<> pool{512}; // from the system pages on first use (decision 0113 item 7)
bool done = false;
int bad = 0, round_trips = 0;
std::size_t received = 0;
bool eof = false;
char line_in[128];
std::size_t line_len = 0;

void kick(void*) noexcept { platform::self_interrupt(uart_line); }

// Panics once `quiet_limit` has passed with no device interrupt and the test not done, so an
// interrupt that is lost fails the test instead of hanging it. (The bulk test has bounds of
// its own, and quiet times.)
constexpr time::duration quiet_limit = time::seconds(10);
task<void> guard(exec::executor& ex, io::cancel_token stop) {
  std::uint64_t seen = platform::interrupts_taken().device;
  time::instant since = ex.now();
  while (!done && !stop.requested()) {
    (void)co_await ex.sleep_for(time::milliseconds(10), stop);
    if (const std::uint64_t taken = platform::interrupts_taken().device; taken != seen) {
      seen = taken;
      since = ex.now();
    }
    if (!done && ex.now() - since > quiet_limit)
      panic("uart demo: no interrupt came");
  }
}

// The Cadence UART's receive interrupt: acknowledge and drain (receive).
task<void> cadence_line(platform::interrupt_source& irq, cadence::uart<bus>& u) {
  bool end = false;
  while (!end && line_len < sizeof line_in - 1) {
    (void)co_await irq.wait(uart_line);
    (void)u.receive([&](char c) {
      ++received;
      if (c == '\n' || c == '\r')
        end = true;
      else if (!end && line_len < sizeof line_in - 1)
        line_in[line_len++] = c;
    });
  }
  line_in[line_len] = 0;
  done = true;
}
// Runs what `start_all` starts in a scope until all of it has ended. A coroutine frame that is
// refused stops those that run, and counts as bad.
template <class Call>
task<void> run_together(Call start_all) {
  try {
    co_await exec::with_scope(start_all);
  } catch (const vtr::failure& failed) {
    platform::print("uart: %s\n", failed.what());
    ++bad;
  }
}
task<void> cadence_app(exec::executor& ex, platform::interrupt_source& irq, cadence::uart<bus>& u) {
  co_await run_together([&](exec::open_scope& scope) {
    scope.start(guard(ex, scope.token()));
    scope.start(cadence_line(irq, u));
  });
}

int cadence_input(const devicetree::blob& t, const devicetree::node& n) {
  const auto reg = t.cpu_reg(n, 0);
  const auto spec = t.interrupt(n, 0);
  if (!reg || !spec || !platform::map_mmio(phys_addr{reg->address}, 0x1000))
    return 1;
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  platform::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(irq, *spec, uart_line)) {
    platform::print("uart: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  cadence::uart<bus> u{bus(reg->address)}; // the console's: its rate is kept
  u.enable_receive_interrupt();
  platform::print("uart: ready for a line\n");
  platform::idle_source idle;
  exec::run(ex, cadence_app(ex, irq, u), idle, irq);
  u.disable_interrupts();
  const auto irqs = platform::interrupts_taken();
  platform::print("uart: %zu bytes received, %llu device interrupts\n", received,
                  static_cast<unsigned long long>(irqs.device));
  platform::print("uart: received line '%s'\n", line_in);
  const bool ok = line_len > 0 && irqs.device > 0;
  platform::print(ok ? "uart demo ok\n" : "uart demo FAILED\n");
  return ok ? 0 : 1;
}

// Services the UART whenever its line fires (and on a kick).
task<void> poller(platform::interrupt_source& irq, port_t& p, io::cancel_token stop) {
  while (!done && !stop.requested()) {
    (void)co_await irq.wait(uart_line, stop);
    p.poll();
  }
}

char pattern(int round, std::size_t i) { return static_cast<char>('a' + (round * 7 + i) % 26); }

// Each test task counts a failure the stream throws (decision 0096) as bad and ends.
task<void> loop_rounds(port_t::stream& s) {
  for (int r = 0; r < rounds; ++r) {
    auto out = pool.try_acquire();
    auto span = out.append(chunk);
    for (std::size_t i = 0; i < chunk; ++i)
      span[i] = static_cast<std::byte>(pattern(r, i));
    auto w = co_await io::write_all(s, std::move(out));
    if (!w.status || *w.status != chunk) {
      ++bad;
      break;
    }
    std::size_t got = 0;
    while (got < chunk) {
      auto c = co_await s.read(pool.try_acquire());
      if (!c.status || *c.status == 0) {
        ++bad;
        break;
      }
      const auto b = c.buffer.bytes();
      for (std::size_t i = 0; i < b.size() && got + i < chunk; ++i)
        if (static_cast<char>(b[i]) != pattern(r, got + i))
          ++bad;
      got += b.size();
      received += b.size();
    }
    if (got != chunk)
      break;
    ++round_trips;
  }
  s.shutdown_write();
  auto c = co_await s.read(pool.try_acquire());
  eof = c.status && *c.status == 0;
}

task<void> loop_test(port_t::stream& s) {
  try {
    co_await loop_rounds(s);
  } catch (const vtr::failure&) {
    ++bad;
  }
  done = true;
  platform::self_interrupt(uart_line); // the poller's last turn
}

task<void> read_line(port_t::stream& s) {
  while (line_len < sizeof line_in - 1) {
    io::completion<std::size_t> c{};
    try {
      c = co_await s.read(pool.try_acquire());
    } catch (const vtr::failure&) {
      ++bad;
      break;
    }
    if (!c.status || *c.status == 0)
      break;
    const auto b = c.buffer.bytes();
    bool end = false;
    for (std::size_t i = 0; i < b.size() && line_len < sizeof line_in - 1; ++i) {
      const char ch = static_cast<char>(b[i]);
      if (ch == '\n' || ch == '\r') {
        end = true;
        break;
      }
      line_in[line_len++] = ch;
    }
    received += b.size();
    if (end)
      break;
  }
  line_in[line_len] = 0;
  done = true;
  platform::self_interrupt(uart_line);
}

task<void> bulk_steps(exec::executor& ex, port_t& p, port_t::stream& s) {
  // The burst fills the receive ring while nothing reads (bounded: 30 s).
  for (int i = 0; i < 3000 && p.counters().received < 512; ++i)
    co_await ex.sleep_for(time::milliseconds(10));
  ring_filled = p.counters().received >= 512;
  constexpr std::size_t write_bytes = lines_per_write * bulk_line;
  for (int first = 0; ring_filled && first < bulk_lines; first += lines_per_write) {
    auto out = pool.try_acquire();
    auto span = out.append(write_bytes);
    for (int k = 0; k < lines_per_write; ++k) {
      const int line = first + k;
      // A fixed two-digit field (bulk_lines < 100): every line is bulk_line bytes long.
      const char tens = static_cast<char>('0' + line / 10),
                 ones = static_cast<char>('0' + line % 10);
      const char head[] = {'b', 'u', 'l', 'k', ' ', tens, ones, ' '};
      for (std::size_t i = 0; i < bulk_line; ++i)
        span[static_cast<std::size_t>(k) * bulk_line + i] =
            static_cast<std::byte>(i < sizeof head      ? head[i]
                                   : i == bulk_line - 1 ? '\n'
                                                        : 'a' + (i - sizeof head) % 26);
    }
    auto w = co_await io::write_all(s, std::move(out));
    if (!w.status || *w.status != write_bytes) {
      ++bad;
      break;
    }
    bulk_sent += write_bytes;
  }
  // Each write pushes what the last left in the ring; the last write's remainder goes out
  // only by the transmit interrupt (bounded: 30 s).
  for (int i = 0; i < 3000 && p.counters().sent < bulk_sent; ++i)
    co_await ex.sleep_for(time::milliseconds(10));
  all_sent = p.counters().sent == bulk_sent;
  while (ring_filled && received < burst_bytes) {
    auto c = co_await s.read(pool.try_acquire());
    if (!c.status || *c.status == 0) {
      ++bad;
      break;
    }
    received += c.buffer.size();
  }
}

task<void> bulk_test(exec::executor& ex, port_t& p, port_t::stream& s) {
  try {
    co_await bulk_steps(ex, p, s);
  } catch (const vtr::failure&) {
    ++bad;
  }
  done = true;
  platform::self_interrupt(uart_line);
}

task<void> app(exec::executor& ex, platform::interrupt_source& irq, port_t& p, port_t::stream& s) {
  // The test comes last: it sets `done`, and nothing that can be refused follows it.
  co_await run_together([&](exec::open_scope& scope) {
    scope.start(poller(irq, p, scope.token()));
    if (!bulk_mode)
      scope.start(guard(ex, scope.token()));
    if (input_mode)
      scope.start(read_line(s));
    else if (bulk_mode)
      scope.start(bulk_test(ex, p, s));
    else
      scope.start(loop_test(s));
  });
}
} // namespace

int vtr::platform::app_main() noexcept {
  const auto& t = platform::tree();
  std::optional<devicetree::node> uart;
  if (const auto chosen = t.find_path("/chosen"))
    if (const auto out = chosen->find("stdout-path"))
      if (const auto path = out->string())
        uart = t.resolve(*path);
  if (uart && input_mode && uart->compatible("cdns,uart-r1p12"))
    return cadence_input(t, *uart);
  if (!uart || !uart->compatible("arm,pl011")) {
    platform::print("uart: the console is not a PL011\n");
    return 1;
  }
  const auto reg = t.cpu_reg(*uart, 0);
  const auto spec = t.interrupt(*uart, 0);
  const std::uint64_t clock_hz = t.clock_rate(*uart, 0).value_or(0);
  if (!reg || !spec || !platform::map_mmio(phys_addr{reg->address}, 0x1000)) {
    platform::print("uart: no registers or interrupt in the tree\n");
    return 1;
  }
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  platform::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(irq, *spec, uart_line)) {
    platform::print("uart: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  port_t p(bus(reg->address), clock);
  p.set_kick(&kick, nullptr);
  const bool loopback = !input_mode && !bulk_mode;
  if (loopback)
    platform::print("uart: loopback test at 0x%llx, clock %llu Hz; the looped bytes follow\n",
                    static_cast<unsigned long long>(reg->address),
                    static_cast<unsigned long long>(clock_hz));
  if (!p.open(clock_hz, 115200, loopback)) {
    platform::print("uart: no divisor for 115200 baud from %llu Hz\n",
                    static_cast<unsigned long long>(clock_hz));
    return 1;
  }
  auto s = p.connect();
  if (input_mode)
    platform::print("uart: ready for a line\n");
  if (bulk_mode)
    platform::print("uart: ready for a burst\n");
  platform::idle_source idle;
  exec::run(ex, app(ex, irq, p, s), idle, irq);
  s.close();
  p.stop(); // interrupts masked, loopback off: the console again
  const auto& n = p.counters();
  const auto irqs = platform::interrupts_taken();
  platform::print(
      "\nuart: %zu bytes received, %llu sent, %llu breaks, %llu errors, %llu overruns, "
      "%llu device interrupts\n",
      received, static_cast<unsigned long long>(n.sent), static_cast<unsigned long long>(n.breaks),
      static_cast<unsigned long long>(n.errors), static_cast<unsigned long long>(n.overruns),
      static_cast<unsigned long long>(irqs.device));
  bool ok = false;
  if (input_mode) {
    platform::print("uart: received line '%s'\n", line_in);
    ok = line_len > 0 && irqs.device > 0 && n.errors == 0;
  } else if (bulk_mode) {
    platform::print("uart: bulk of %zu bytes written after a %s receive ring, %s, %zu of %zu "
                    "bytes read, %d bad\n",
                    bulk_sent, ring_filled ? "full" : "NOT full",
                    all_sent ? "all sent" : "NOT all sent", received, burst_bytes, bad);
    ok = ring_filled && all_sent && bulk_sent == static_cast<std::size_t>(bulk_lines) * bulk_line &&
         received == burst_bytes && bad == 0 && n.errors == 0 && n.overruns == 0;
  } else {
    platform::print("uart: %d of %d round trips, %d bad, end of file %s\n", round_trips, rounds,
                    bad, eof ? "after the BREAK" : "MISSING");
    ok = round_trips == rounds && bad == 0 && eof && n.breaks == 1 &&
         irqs.device >= static_cast<std::uint64_t>(rounds);
  }
  platform::print(ok ? "uart demo ok\n" : "uart demo FAILED\n");
  return ok ? 0 : 1;
}
