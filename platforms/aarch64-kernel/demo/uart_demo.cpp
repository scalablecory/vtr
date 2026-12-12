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
#include <cstring>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/cadence/uart.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {
using namespace vtr;
using bus = regs::mmio_bus<>;
using port_t = arm::pl011::port<bus, platform::clock>;

#ifdef VTR_UART_INPUT
constexpr bool input_mode = true;
#else
constexpr bool input_mode = false;
#endif
constexpr unsigned uart_line = 3;
constexpr int rounds = 64;
constexpr std::size_t chunk = 16;

fixed_buffer_pool<256, 8> pool;
bool done = false;
int bad = 0, round_trips = 0;
std::size_t received = 0;
bool eof = false;
char line_in[128];
std::size_t line_len = 0;

void kick(void*) noexcept { platform::self_interrupt(uart_line); }

// The Cadence UART's receive interrupt: drain the FIFO, acknowledge, rearm the line.
task<void> cadence_line(exec::interrupt_source& irq, cadence::uart<bus>& u) {
  bool end = false;
  while (!end && line_len < sizeof line_in - 1) {
    (void)co_await irq.wait(uart_line);
    for (int c = u.get(); c >= 0; c = u.get()) {
      ++received;
      if (c == '\n' || c == '\r') {
        end = true;
        break;
      }
      if (line_len < sizeof line_in - 1)
        line_in[line_len++] = static_cast<char>(c);
    }
    (void)u.ack();
    platform::rearm_irq(uart_line);
  }
  line_in[line_len] = 0;
}

int cadence_input(const devicetree::blob& t, const devicetree::node& n) {
  const auto reg = t.cpu_reg(n, 0);
  const auto spec = t.interrupt(n, 0);
  if (!reg || !spec || !platform::map_mmio(phys_addr{reg->address}, 0x1000))
    return 1;
  platform::clock clock;
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(*spec, uart_line)) {
    platform::print("uart: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  cadence::uart<bus> u{bus(reg->address)}; // the console's: its rate is kept
  u.enable_receive_interrupt();
  platform::print("uart: ready for a line\n");
  platform::idle_source idle;
  exec::run(ex, cadence_line(irq, u), idle, irq);
  u.disable_interrupts();
  const auto irqs = platform::interrupts_taken();
  platform::print("uart: %zu bytes received, %llu device interrupts\n", received,
                  static_cast<unsigned long long>(irqs.device));
  platform::print("uart: received line '%s'\n", line_in);
  const bool ok = line_len > 0 && irqs.device > 0;
  platform::print(ok ? "uart demo ok\n" : "uart demo FAILED\n");
  return ok ? 0 : 1;
}

// Services the UART whenever its line fires (and on a kick), then rearms it.
task<void> poller(exec::interrupt_source& irq, port_t& p) {
  while (!done) {
    (void)co_await irq.wait(uart_line);
    p.poll();
    platform::rearm_irq(uart_line);
  }
}

char pattern(int round, std::size_t i) { return static_cast<char>('a' + (round * 7 + i) % 26); }

task<void> loop_test(port_t::stream& s) {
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
  if (!s.shutdown_write())
    ++bad;
  auto c = co_await s.read(pool.try_acquire());
  eof = c.status && *c.status == 0;
  done = true;
  platform::self_interrupt(uart_line); // the poller's last turn
}

task<void> read_line(port_t::stream& s) {
  while (line_len < sizeof line_in - 1) {
    auto c = co_await s.read(pool.try_acquire());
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

task<void> app(exec::executor& ex, exec::interrupt_source& irq, port_t& p, port_t::stream& s) {
  exec::task_scope scope(ex);
  scope.spawn(poller(irq, p));
  if (input_mode)
    scope.spawn(read_line(s));
  else
    scope.spawn(loop_test(s));
  co_await scope.join();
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
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(*spec, uart_line)) {
    platform::print("uart: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  port_t p(bus(reg->address), clock);
  p.set_kick(&kick, nullptr);
  if (!input_mode)
    platform::print("uart: loopback test at 0x%llx, clock %llu Hz; the looped bytes follow\n",
                    static_cast<unsigned long long>(reg->address),
                    static_cast<unsigned long long>(clock_hz));
  if (!p.open(clock_hz, 115200, !input_mode)) {
    platform::print("uart: no divisor for 115200 baud from %llu Hz\n",
                    static_cast<unsigned long long>(clock_hz));
    return 1;
  }
  auto s = p.connect();
  if (input_mode)
    platform::print("uart: ready for a line\n");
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
  } else {
    platform::print("uart: %d of %d round trips, %d bad, end of file %s\n", round_trips, rounds,
                    bad, eof ? "after the BREAK" : "MISSING");
    ok = round_trips == rounds && bad == 0 && eof && n.breaks == 1 &&
         irqs.device >= static_cast<std::uint64_t>(rounds);
  }
  platform::print(ok ? "uart demo ok\n" : "uart demo FAILED\n");
  return ok ? 0 : 1;
}
