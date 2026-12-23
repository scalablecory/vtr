// COM1 serial console; formatting is vtr/core/printf.hpp's, shared with the other machines.
#include "core_setup.hpp"

#include <vtr/core/printf.hpp>
#include <vtr/machine/serial_line.hpp>
#include <vtr/x86_64/x86_64.hpp>
#if VTR_MAX_CORES > 1
#include <atomic>
#endif

namespace vtr::x86_64 {
#if VTR_MAX_CORES > 1
namespace detail {
// Once other cores run, one write or print at a time goes to the wire, so that two cores'
// lines do not interleave character by character (smp_overflow_qemu lost its expected
// line to that, 2026-12-13). The single-core profile has none of this.
namespace {
bool console_shared = false; // set by start_cores before the first other core runs
constexpr unsigned no_owner = ~0u;
std::atomic<unsigned> console_owner{no_owner};
} // namespace
void share_console() noexcept { console_shared = true; }
} // namespace detail
namespace {
// Holds the console for one write or print. A core that faults while printing (a stack
// overflow inside print) prints its report through its own hold, and a core that waits
// longer than any line takes (about a second) prints anyway: a core that died holding the
// console must not silence another's panic.
class console_hold {
public:
  console_hold() noexcept {
    if (!detail::console_shared)
      return;
    const unsigned me = this_core();
    if (detail::console_owner.load(std::memory_order_relaxed) == me)
      return;
    for (std::uint32_t spin = 0; spin < (1u << 24); ++spin) {
      unsigned expected = detail::no_owner;
      if (detail::console_owner.compare_exchange_weak(expected, me, std::memory_order_acquire,
                                                      std::memory_order_relaxed)) {
        held_ = true;
        return;
      }
      cpu::pause();
    }
  }
  ~console_hold() {
    if (held_)
      detail::console_owner.store(detail::no_owner, std::memory_order_release);
  }
  console_hold(const console_hold&) = delete;
  console_hold& operator=(const console_hold&) = delete;

private:
  bool held_ = false;
};
} // namespace
#else
namespace {
struct console_hold {};
} // namespace
#endif

namespace {
constexpr std::uint16_t com1 = 0x3f8;
bool serial_ready = false;

void serial_init() noexcept {
  cpu::outb(com1 + 1, 0x00); // no interrupts
  cpu::outb(com1 + 3, 0x80); // DLAB
  cpu::outb(com1 + 0, 0x01); // 115200 baud
  cpu::outb(com1 + 1, 0x00);
  cpu::outb(com1 + 3, 0x03); // 8N1
  cpu::outb(com1 + 2, 0xc7); // FIFO on, clear, 14-byte threshold
  cpu::outb(com1 + 4, 0x03); // DTR, RTS
  serial_ready = true;
}
struct com1_port {
  static bool room() noexcept { return cpu::inb(com1 + 5) & 0x20; } // LSR.THRE
  static void send(std::uint8_t c) noexcept { cpu::outb(com1, c); }
  static std::uint64_t ticks() noexcept { return cpu::rdtsc(); }
  // 100 ms at 3 GHz, 50 to 300 ms from 6 GHz to 1: the console is used before the counter's
  // frequency is known.
  static std::uint64_t stall_ticks() noexcept { return 300'000'000; }
  static void pause() noexcept { cpu::pause(); }
};
constinit machine::serial_line<com1_port> line;

struct serial_sink {
  void operator()(char c) noexcept { line.put(c); }
};

// A line write_some began and has not finished: set and cleared by write_some; write and
// vprint end it with a newline before their own text.
bool paced_line_open = false;
// The transmit FIFO's depth as write_some found it (16 on a 16550A, 1 without a FIFO); 0
// until its first call.
std::uint8_t fifo_depth = 0;

// Ends the line write_some left open (its print finds it closed: one call deep). Through
// print, which every image links, so an image that never paces links nothing more for it.
[[gnu::noinline]] void end_paced_line() noexcept {
  paced_line_open = false;
  print("\n");
}

// Says what a stall lost, now that the port takes text again: print finds no stall then.
[[gnu::noinline]] void tell_lost(std::uint64_t lost) noexcept {
  print("\nvtr: console: %llu characters lost\n", static_cast<unsigned long long>(lost));
  line.not_told(lost);
}
void begin_text() noexcept {
  if (const std::uint64_t lost = line.begin()) [[unlikely]]
    tell_lost(lost);
  if (paced_line_open)
    end_paced_line();
}
} // namespace

void console_init() noexcept { serial_init(); }

void console_try_again() noexcept { line.try_again(); }

std::size_t write_some(const char* str, std::size_t n) noexcept {
  if (!serial_ready)
    serial_init();
  if (fifo_depth == 0)
    fifo_depth = (cpu::inb(com1 + 2) & 0xc0) == 0xc0 ? 16 : 1; // IIR: FIFOs enabled
  [[maybe_unused]] const console_hold hold;
  if (n == 0 || !(cpu::inb(com1 + 5) & 0x20)) // LSR.THRE: the FIFO is empty
    return 0;
  const std::size_t take = n < fifo_depth ? n : fifo_depth;
  for (std::size_t i = 0; i < take; ++i)
    cpu::outb(com1, static_cast<std::uint8_t>(str[i]));
  paced_line_open = str[take - 1] != '\n';
  return take;
}
bool paced_line_unfinished() noexcept { return paced_line_open; }

void write(const char* str, std::size_t n) noexcept {
  if (!serial_ready)
    serial_init();
  [[maybe_unused]] const console_hold hold;
  begin_text();
  serial_sink s;
  for (std::size_t i = 0; i < n; ++i)
    s(str[i]);
}
void write(const char* str) noexcept {
  std::size_t n = 0;
  while (str[n])
    ++n;
  write(str, n);
}
void vprint(const char* fmt, va_list ap) noexcept {
  if (!serial_ready)
    serial_init();
  [[maybe_unused]] const console_hold hold;
  begin_text();
  serial_sink s;
  vprintf_to(s, fmt, ap);
}
void print(const char* fmt, ...) noexcept {
  va_list ap;
  va_start(ap, fmt);
  vprint(fmt, ap);
  va_end(ap);
}
std::size_t vformat(char* out, std::size_t n, const char* fmt, va_list ap) noexcept {
  buffer_sink s{out, n};
  vprintf_to(s, fmt, ap);
  s.terminate();
  return s.len < n ? s.len : (n ? n - 1 : 0);
}
std::size_t format(char* out, std::size_t n, const char* fmt, ...) noexcept {
  va_list ap;
  va_start(ap, fmt);
  const std::size_t r = vformat(out, n, fmt, ap);
  va_end(ap);
  return r;
}

} // namespace vtr::x86_64
