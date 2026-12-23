// Fuzz target: what an SDIO card says. Its registers of function 0 (CCCR, FBRs and CIS
// chains) and every answer come from the input, and so do lost and damaged commands and an
// interrupt that is held or not. The bus starts such a card and then uses it. Whatever the
// card says, every operation ends within a bounded number of steps in a value or in one of
// the documented failures, moves exactly the bytes asked for, and gives its lease back.
//
// The input: one byte that says where the registers begin in it, then the bytes that steer
// the answers, then the registers. A register past the end of the input reads as the byte
// at its address modulo what there is, so that a short input still makes a chain anywhere.
#include <cstdlib>
#include <cstring>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sdio/bus.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

struct hostile_host {
  const std::uint8_t *steer, *registers;
  std::size_t steers, size;
  std::size_t at = 0;
  intrusive_list<sd::request> queue{};
  sdio::interrupt_fn fn = nullptr;
  void* context = nullptr;

  std::uint8_t next() noexcept { return at < steers ? steer[at++] : std::uint8_t{0}; }

  bool card_present() const noexcept { return true; }
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept { return hz; }
  io::result<void> set_bus_width(std::uint8_t) noexcept { return {}; }
  void submit(sd::request& r) noexcept { queue.push_back(r); }
  void arm_card_interrupt(sdio::interrupt_fn f, void* c) noexcept {
    fn = f;
    context = c;
  }
  void disarm_card_interrupt() noexcept { fn = nullptr; }

  // The undisturbed answer: enough for a card to be found, registers from the input.
  std::uint32_t answer(const sd::command& c) noexcept {
    if (c.index == sdio::cmd::io_send_op_cond)
      return 0xa030'0000u | std::uint32_t{next()} << 24;
    if (c.index == sdio::cmd::io_rw_direct && (c.argument >> 31) == 0 && size != 0)
      return 0x1000u | registers[((c.argument >> 9) & 0x1'ffff) % size];
    return c.index == sd::cmd::send_relative_addr ? 0x1234'0000u : 0x1000u;
  }

  bool poll() noexcept {
    if (fn != nullptr && (next() & 1) != 0) {
      const sdio::interrupt_fn call = std::exchange(fn, nullptr);
      call(context);
      return true;
    }
    sd::request* r = queue.pop_front();
    if (r == nullptr)
      return false;
    const std::uint8_t how = next();
    r->status = {};
    if (r->token.requested())
      r->status = std::unexpected(io::error::canceled);
    else if (how == 0xff)
      r->status = std::unexpected(io::error::timed_out);
    else if (how == 0xfe)
      r->status = std::unexpected(io::error::io_failure);
    else if (how == 0xfd)
      r->status = std::unexpected(io::error::not_connected);
    if (r->status) {
      r->response[0] = answer(r->cmd);
      if (how >= 0xf0) // flags, or another word altogether
        r->response[0] ^= std::uint32_t{next()} << 8 | std::uint32_t{next()} << 24;
      const bool refused =
          r->cmd.index == sdio::cmd::io_rw_extended && (r->response[0] & sdio::flag::failures) != 0;
      if (refused || how == 0xef)
        r->status = std::unexpected(io::error::io_failure); // refused, or its data failed
      else if (r->data == sd::data_direction::read)
        std::memset(r->buffer.append(r->block_size * r->blocks).data(), how,
                    std::size_t{r->block_size} * r->blocks);
      if (r->data != sd::data_direction::none &&
          (r->block_size == 0 || r->block_size > 512 || r->blocks == 0 || r->blocks > 511))
        std::abort(); // no controller takes this
    }
    r->on_complete(*r);
    return true;
  }
};

using bus_type = sdio::bus<hostile_host>;

struct outcome {
  bool done = false, bad = false;
};

task<void> use(bus_type& bus, std::uint8_t n, buffer_pool& pool, outcome& out) {
  auto f = bus.function(n);
  if (!co_await f.enable({}))
    out.bad = true; // nothing cancels it
  if (f.info().max_block_size == 0)
    out.bad = true;
  (void)co_await f.write_byte(1, 2);
  auto got = co_await f.read(0x1'0000, sdio::addressing::counting, 1500, pool.try_acquire());
  if (!got.status || *got.status != 1500 || got.buffer.size() != 1500)
    out.bad = true;
  auto put = co_await f.write(3, sdio::addressing::fixed, std::move(got.buffer));
  if (!put.status || put.buffer.size() != 1500)
    out.bad = true;
}

task<void> wait(bus_type& bus, std::uint8_t mask, io::cancel_token stop, outcome& out) {
  auto got = co_await bus.wait_interrupt(mask, stop);
  if (got && (*got & mask) == 0)
    out.bad = true;
}

// Runs `what`, whose failures are the kinds the README's Errors documents. Any other escapes
// the detached task, which panics: a crash.
task<void> guarded(task<void> what) {
  try {
    co_await std::move(what);
  } catch (const vtr::io_failure&) {
  } catch (const vtr::state_conflict&) {
  } catch (const vtr::invalid_argument&) {
  }
}

task<void> start(bus_type& bus) { (void)co_await bus.start(); }

task<void> drive(exec::executor& ex, bus_type& bus, buffer_pool& pool, outcome& out) {
  co_await guarded(start(bus));
  for (std::uint8_t n = 1; n <= 2 && bus.started(); ++n) {
    co_await guarded(use(bus, n, pool, out));
    io::cancel_source stop;
    exec::executor::deadline limit(ex, stop, ex.now() + time::milliseconds(20));
    co_await guarded(wait(bus, static_cast<std::uint8_t>(1u << n), stop.token(), out));
    if (pool.available() != 1)
      out.bad = true; // a failure kept the lease
  }
  out.done = true;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2)
    return 0;
  const std::size_t split = 1 + data[0] % (size - 1);
  hostile_host host{data + 1, data + split, split - 1, size - split};
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 1> pool;
  bus_type bus(ex, host);
  outcome out;
  start_detached(drive(ex, bus, pool, out));
  for (int i = 0; i < 400'000 && !out.done; ++i) {
    bool progress = ex.fire_timers() > 0;
    progress |= ex.run_ready(16) > 0;
    progress |= host.poll();
    if (!progress) {
      const time::instant next = ex.next_timer();
      if (next == time::instant::max())
        break;
      world.wait(next);
    }
  }
  if (!out.done || out.bad)
    std::abort();
  return 0;
}
