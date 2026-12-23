// flash example: a record in memory flash that a power cut cannot leave half written. Each
// update goes into the erase unit that does not hold the newest record, and a check word
// says whether a record is whole. The power is cut at every step of an update; what is
// read afterwards is always the old record or the new one.
#include <array>
#include <cstdio>
#include <cstring>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

constexpr std::uint32_t unit = 4096, page = 256;
struct record {
  std::uint32_t version = 0, value = 0, check = 0;
};
// Not satisfied by an erased record, which is all ones.
constexpr std::uint32_t check_of(const record& r) { return r.version ^ r.value ^ 0x5afec0de; }

// The newest complete record of the two units, or version 0.
task<record> load(flash::memory_device& d, buffer_pool& pool, std::uint32_t& where) {
  record newest;
  for (std::uint32_t i = 0; i < 2; ++i) {
    auto got = co_await d.read(std::uint64_t{i} * unit, sizeof(record), pool.try_acquire());
    record r;
    std::memcpy(&r, got.buffer.bytes().data(), sizeof(r));
    if (r.check == check_of(r) && r.version > newest.version) {
      newest = r;
      where = i;
    }
  }
  co_return newest;
}

task<void> store(flash::memory_device& d, buffer_pool& pool, std::uint32_t value) {
  std::uint32_t where = 1;
  const record old = co_await load(d, pool, where);
  const std::uint64_t to = std::uint64_t{1 - where} * unit;
  (void)co_await d.erase(to, unit);
  record next{old.version + 1, value, 0};
  next.check = check_of(next);
  lease data = pool.try_acquire();
  std::memcpy(data.append(sizeof(next)).data(), &next, sizeof(next));
  (void)co_await d.program(to, std::move(data));
}

// Cuts the update at `step`; true when the record read afterwards is the old or the new.
task<void> cut_once(flash::memory_device& d, buffer_pool& pool, unsigned step, bool& ok,
                    bool& cut) {
  co_await store(d, pool, 100);
  co_await store(d, pool, 200);
  d.cut_at(step);
  try {
    co_await store(d, pool, 300);
  } catch (const vtr::io_failure&) {
    cut = true;
  }
  d.power_on();
  std::uint32_t where = 0;
  const record r = co_await load(d, pool, where);
  ok = r.value == 300 || (cut && r.value == 200);
}

} // namespace

int main() {
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  static std::array<std::byte, 2 * unit> media;
  static std::array<flash::unit_state, 2 * unit> units;
  fixed_buffer_pool<page, 2> pool;
  unsigned cuts = 0;
  for (unsigned step = 0;; ++step) {
    media = {};
    units = {};
    flash::memory_device device(ex, media, units);
    bool ok = false, cut = false;
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(cut_once(device, pool, step, ok, cut), &hook);
    while (!hook.done) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(16) > 0;
      if (!progress)
        w.wait(ex.next_timer());
    }
    if (!ok) {
      std::printf("flash: cut at step %u lost the record\n", step);
      return 1;
    }
    if (!cut)
      break;
    ++cuts;
  }
  std::printf("flash: an update cut at each of its %u steps keeps the old record or the new\n",
              cuts);
  return cuts == 4 ? 0 : 1;
}
