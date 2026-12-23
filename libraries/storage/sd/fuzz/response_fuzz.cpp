// Fuzz target: what an SD card (through its controller) answers. A hostile host completes
// every request with an outcome, response words and (for reads) a number of bytes taken
// from the input; the card driver initializes and then reads and writes: once as sd::card,
// once as sd::high_speed_card, with a switch status from the input. Whatever the
// card says, the driver must finish every operation (no hang, no spin: the run is
// bounded), never report more bytes than the lease holds, and give every lease back.
#include <cstdlib>
#include <cstring>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

struct hostile_host {
  const std::uint8_t* data;
  std::size_t size, at = 0;
  intrusive_list<sd::request> q;

  std::uint8_t next() noexcept { return at < size ? data[at++] : 0; }
  std::uint32_t word() noexcept {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
      v = (v << 8) | next();
    return v;
  }
  bool card_present() const noexcept { return true; }
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept { return hz; }
  io::result<void> set_bus_width(std::uint8_t) noexcept { return {}; }
  bool has_high_speed() const noexcept { return true; }
  io::result<void> set_high_speed(bool) noexcept { return {}; }
  void submit(sd::request& r) noexcept { q.push_back(r); }
  bool poll() noexcept {
    sd::request* r = q.pop_front();
    if (r == nullptr)
      return false;
    const std::uint8_t how = next();
    if (r->token.requested() || at >= size) {
      r->status = std::unexpected(io::error::canceled);
    } else if (how % 8 == 1) {
      r->status = std::unexpected(io::error::timed_out);
    } else if (how % 8 == 2) {
      r->status = std::unexpected(io::error::io_failure);
    } else if (how % 8 == 3) {
      r->status = std::unexpected(io::error::not_connected);
    } else {
      r->status = {};
      for (auto& w : r->response)
        w = word();
      if (r->data == sd::data_direction::read) {
        // Up to what was asked, or a hostile amount short of it; never past the lease.
        std::size_t n = sd::data_bytes(*r);
        if (how & 0x80)
          n = std::min<std::size_t>(n, word() % (n + 1));
        n = std::min<std::size_t>(n, r->buffer.tailroom());
        const std::span<std::byte> out = r->buffer.append(static_cast<std::uint32_t>(n));
        std::memset(out.data(), 0x5a, n);
        if (r->cmd.index == sd::cmd::switch_func && n > 16) // what the driver reads of it
          for (std::size_t i : {12u, 13u, 16u})
            out[i] = std::byte{next()};
      }
    }
    r->on_complete(*r);
    return true;
  }
};

struct outcome {
  bool done = false;
  bool bad = false;
};

// One request (0: a read, 1: a write, 2: a flush). A value comes back with its lease.
template <class Card>
task<void> step(Card& c, buffer_pool& pool, std::uint64_t lba, int kind, outcome& o) {
  if (kind == 0) {
    auto r = co_await c.read_blocks(lba, 2, pool.try_acquire());
    if (r.buffer.empty() || (r.status && *r.status != r.buffer.size()))
      o.bad = true;
  } else if (kind == 1) {
    lease w = pool.try_acquire();
    std::memset(w.append(512).data(), 1, 512);
    auto x = co_await c.write_blocks(lba, std::move(w));
    if (x.buffer.empty())
      o.bad = true;
  } else {
    (void)co_await c.flush();
  }
}

// Each request's failure is one of the kinds the README's Errors documents, caught here (a
// fuzz entry's conversion boundary, decision 0096 item 17); any other escapes the detached
// task, which panics: a crash.
template <class Card>
task<void> drive(Card& c, buffer_pool& pool, outcome& o) {
  if (co_await c.init({})) {
    for (std::uint64_t lba : {std::uint64_t{0}, std::uint64_t{3}}) {
      for (int kind = 0; kind < 3; ++kind) {
        try {
          co_await step(c, pool, lba, kind, o);
        } catch (const vtr::io_failure&) {
        } catch (const vtr::state_conflict&) {
        } catch (const vtr::invalid_argument&) {
        }
      }
    }
  }
  if (pool.available() != 4)
    o.bad = true; // a thrown failure kept its lease
  o.done = true;
}

template <class Card>
void run(const std::uint8_t* data, std::size_t size) {
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 4> pool;
  hostile_host h{data, size, 0, {}};
  {
    Card c(h, ex);
    outcome o;
    struct hook_t : detached_hook {
    } hook;
    hook.on_done = [](detached_hook*) noexcept {};
    start_detached(drive(c, pool, o), &hook);
    for (int i = 0; i < 200'000 && !o.done; ++i) {
      bool p = ex.fire_timers() > 0;
      p |= ex.run_ready(16) > 0;
      p |= h.poll();
      if (!p) {
        const auto d = ex.next_timer();
        if (d == time::instant::max())
          break;
        w.wait(d);
      }
    }
    if (!o.done || o.bad)
      std::abort();
  }
  if (pool.available() != 4)
    std::abort();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  run<sd::card<hostile_host, exec::executor>>(data, size);
  run<sd::high_speed_card<hostile_host, exec::executor>>(data, size);
  return 0;
}
