// A hostile line: the input is what arrives at a PL011 (characters with any flags: framing
// and parity errors, BREAKs, overruns), interleaved with the program's reads, writes and
// shutdowns and with the line's steps. The port must never misuse the UART (read an
// empty FIFO, write a full one, reprogram it running), and a read must deliver exactly
// the good characters that arrived before the first BREAK, in order, then end of file.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {
using namespace vtr;
namespace p = arm::pl011;
struct fake_clock {
  std::int64_t* ns;
  time::instant now() const noexcept { return {*ns += 1000}; }
};
using port_t = p::port<arm::testing::pl011_model::space::bus_type, fake_clock, 64, 64>;

struct state {
  arm::testing::pl011_model m;
  std::int64_t ns = 0;
  port_t port{m.bus(), fake_clock{&ns}};
  fixed_buffer_pool<256, 4> pool;
  std::string expected, got;
  bool ended = false, eof = false, reading = false, writing = false;
};

// The stream throws what decision 0096 says it throws: invalid_argument for a read with
// an empty pool's lease, state_conflict (closed) for a write after the shutdown and for
// what still waits at the final close. Any other kind escapes, and the detached task
// panics.
task<void> read_once(port_t::stream& s, state& st) {
  st.reading = true;
  io::completion<std::size_t> c{std::unexpected(io::error::closed), {}};
  try {
    c = co_await s.read(st.pool.try_acquire());
  } catch (const vtr::invalid_argument&) {
  } catch (const vtr::state_conflict&) {
  }
  st.reading = false;
  if (!c.status)
    co_return;
  if (*c.status == 0)
    st.eof = true;
  else
    st.got.append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
}
task<void> write_once(port_t::stream& s, state& st, std::uint8_t n) {
  st.writing = true;
  auto l = st.pool.try_acquire();
  if (l)
    std::memset(l.append(n % 200 + 1).data(), 'w', n % 200 + 1);
  try {
    (void)co_await s.write(std::move(l));
  } catch (const vtr::state_conflict&) {
  }
  st.writing = false;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  auto st = std::make_unique<state>();
  if (!st->port.open(48'000'000, 115200))
    std::abort();
  auto s = st->port.connect();
  for (std::size_t i = 0; i + 1 < size; i += 2) {
    const std::uint8_t op = data[i], arg = data[i + 1];
    // op % 6 picks the action; for an arriving character, (op / 6) % 16 its flags (FE, PE,
    // BE, OE as bits 0 to 3): '`' a good character, 'f' a framing error, '$' a BREAK.
    switch (op % 6) {
    case 0: {
      const auto flags = static_cast<std::uint16_t>(((op / 6) % 16) << 8);
      if (st->m.rx.size() < arm::testing::pl011_model::depth) {
        st->m.receive(static_cast<std::uint16_t>(arg | flags));
        if (!st->ended && !(flags & (p::dr_fe | p::dr_pe | p::dr_be)))
          st->expected.push_back(static_cast<char>(arg));
        if (flags & p::dr_be)
          st->ended = true;
      }
      break;
    }
    case 1:
      st->m.step();
      break;
    case 2:
      st->port.poll();
      break;
    case 3:
      if (!st->reading)
        start_detached(read_once(s, *st));
      break;
    case 4:
      if (!st->writing)
        start_detached(write_once(s, *st, arg));
      break;
    default:
      if (arg % 4 == 0)
        s.shutdown_write(); // the stream stays open until the end: never throws here
      break;
    }
  }
  // Drain: everything that arrived is read.
  for (int k = 0; k < 64 && !st->eof; ++k) {
    st->port.poll();
    if (!st->reading)
      start_detached(read_once(s, *st));
    st->port.poll();
    if (!st->ended && st->m.rx.empty() && !st->reading)
      break;
  }
  if (st->m.misuse)
    std::abort();
  // Overruns in the model (a full FIFO) are refused above, so nothing good is lost.
  if (st->got != st->expected.substr(0, st->got.size()))
    std::abort();
  if (st->ended && st->eof && st->got != st->expected)
    std::abort();
  s.close();
  st->port.poll();
  return 0;
}
