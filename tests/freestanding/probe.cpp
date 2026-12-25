// Compiled only in the freestanding profile (kvm-x86_64): proves the freestanding-capable
// libraries and the standard headers they rely on build without a hosted runtime
// (decision 0005 feature-probe matrix).
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <new>
#include <optional>
#include <source_location>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/arena/arena_from.hpp>
#include <vtr/arena/arena_vector.hpp>
#include <vtr/buffer/chain.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/buffer/shared.hpp>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/fixed_frames.hpp>
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/callback.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/within.hpp>
#include <vtr/parse/feeder.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/text.hpp>
#include <vtr/time/timer_heap.hpp>
#include <vtr/time/timer_queue.hpp>

#if __STDC_HOSTED__
#error "probe must be compiled freestanding"
#endif

namespace {
vtr::task<int> child() { co_return 1; }
vtr::task<void> parent(int* out) { *out = co_await child(); }
vtr::task<void> rests(vtr::exec::executor& ex, bool* out) {
  const auto rested =
      co_await vtr::io::within(ex, vtr::time::milliseconds(1), [&](vtr::io::cancel_token stop) {
        return ex.sleep_for(vtr::time::seconds(1), stop);
      });
  *out = rested.has_value();
}
// A whole program on a board's machine, in every shape that vtr/exec has for tasks together.
vtr::task<bool> looks(vtr::exec::executor& ex, vtr::io::cancel_token stop) {
  co_return bool(co_await ex.sleep_for(vtr::time::milliseconds(1), stop));
}
vtr::task<void> notes(vtr::exec::executor& ex, vtr::io::cancel_token stop, int& count) {
  const bool seen = co_await looks(ex, stop);
  count += seen ? 1 : 0;
}
// Turns, a lock and an answer of a full channel.
vtr::task<int> agrees(vtr::exec::executor& ex) {
  vtr::sync::semaphore places(ex, 1);
  vtr::sync::mutex door(ex);
  vtr::sync::channel<int, 1> belt(ex);
  const auto turn = co_await places.take();
  const auto lock = [&](vtr::io::cancel_token stop) { return door.lock(stop); };
  const auto inside = co_await vtr::io::within(ex, vtr::time::seconds(1), lock);
  const bool sent = bool(co_await belt.send(1));
  const bool full = belt.try_send(2) == vtr::sync::send_outcome::full;
  co_return int(bool(turn)) + int(bool(inside)) + int(sent) + int(full);
}
vtr::task<int> program(vtr::exec::executor& ex) {
  const auto look = [&](vtr::io::cancel_token stop) { return looks(ex, stop); };
  const auto [here, there] = co_await vtr::exec::when_all(look, look);
  const auto first = co_await vtr::exec::when_any(look, look);
  const auto answer = co_await vtr::exec::first_answer(look, look);
  const bool in_time = co_await vtr::io::within(ex, vtr::time::seconds(1), look);
  int noted = 0;
  co_await vtr::exec::with_scope([&](vtr::exec::open_scope& scope) {
    for (int i = 0; i < 3; ++i)
      scope.start(notes(ex, scope.token(), noted));
  });
  const auto [one, two] = co_await vtr::when_all(child(), child());
  const int agreed = co_await agrees(ex);
  co_return here + there + int(first.index) + int(answer.index) + in_time + noted + one + two +
      agreed;
}
// A board's own source of events, awaited by a task whose frames lie in memory of its own.
vtr::task<void> hears(std::allocator_arg_t, auto& /*frames*/, vtr::exec::executor& ex,
                      vtr::callback_done<int>& bell, int& heard) {
  heard += co_await vtr::callback<int>([&](auto done) { bell = done; });
  const auto rung = co_await vtr::exec::callback<int>(ex, {}, [&](auto done) {
    bell = done;
    return [&]() noexcept { heard = -1; };
  });
  heard += rung.value_or(0);
}
struct board {
  vtr::time::instant at{};
  vtr::time::instant now() noexcept { return at; }
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant until) noexcept { at = until; }
};

// A message is two bytes: the least for which a feeder keeps one.
struct pair_kernel {
  template <class It, class End, class Sink>
  vtr::parse::status run(It& pos, End end, Sink& sink) {
    if (!vtr::parse::available(pos, end, 2))
      return vtr::parse::status::need_more;
    const It first = pos;
    ++pos;
    ++pos;
    sink(vtr::parse::span_of(first, pos));
    return vtr::parse::status::done;
  }
};
int bytes_fed() {
  static vtr::parse::feeder<pair_kernel, 2> feeder;
  int bytes = 0;
  auto count = [&](std::span<const char> part) { bytes += static_cast<int>(part.size()); };
  for (const std::string_view text : {std::string_view("abc"), std::string_view("d")}) {
    std::span<const char> piece = text;
    while (feeder.feed(piece, count) == vtr::parse::status::done) {
    }
  }
  return bytes;
}

// Lists in arenas over a pool and over the default heap.
int listed(vtr::buffer_pool& pool) {
  auto in_pool = vtr::alloc::arena_from(pool, vtr::alloc::only);
  auto in_heap = vtr::alloc::arena_from(vtr::alloc::default_heap);
  vtr::alloc::arena_vector<int> numbers(in_pool);
  vtr::alloc::arena_vector<char> text(in_heap);
  const bool added = numbers.push_back(1) && text.append("one");
  return added ? static_cast<int>(numbers.size() + text.size()) : 0;
}
} // namespace

extern "C" bool vtr_freestanding_limit(vtr::exec::executor& ex) {
  static bool rested = false;
  vtr::start_detached(rests(ex, &rested));
  return rested;
}

extern "C" int vtr_freestanding_callback(vtr::exec::executor& ex) {
  static vtr::fixed_frames<2, 1024> frames;
  static vtr::callback_done<int> bell{{}};
  static int heard = 0;
  vtr::start(std::allocator_arg, frames, hears(std::allocator_arg, frames, ex, bell, heard),
             [](const std::exception&) { heard = -2; });
  bell(1);
  bell(2);
  return heard;
}

extern "C" int vtr_freestanding_queue(std::int64_t at) {
  struct alarm : vtr::time::timer_node {};
  alarm bell;
  vtr::time::timer_queue<alarm> due;
  due.insert(bell);
  due.move(bell, vtr::time::instant{at});
  const vtr::time::text when(due.first()->when.since_epoch());
  due.erase(bell);
  return when.c_str()[0];
}

extern "C" int vtr_freestanding_program() {
  board machine;
  return vtr::exec::run(machine, program);
}

extern "C" int vtr_freestanding_run(vtr::exec::executor& ex) {
  return vtr::exec::run(child()) + vtr::exec::run(ex, child());
}

extern "C" int vtr_freestanding_probe() {
  static vtr::fixed_buffer_pool<256, 4> pool;
  static vtr::time::timer_heap timers;
  static vtr::object_pool<int> objects;
  auto l = pool.try_acquire(vtr::share_headroom<vtr::local_count>);
  l.append(10);
  auto s = vtr::share<vtr::local_count>(std::move(l));
  vtr::time::timer_node n;
  n.when = vtr::time::instant{5};
  timers.insert(n);
  timers.erase(n); // n lives on this frame
  int out = 0;
  vtr::start_detached(parent(&out));
  static vtr::paged_buffer_pool<> paged(512);
  auto from_slab = paged.try_acquire();
  auto object = objects.acquire(2);
  return static_cast<int>(s.size()) + out + (object ? *object : 0) +
         static_cast<int>(from_slab.capacity()) + bytes_fed() + listed(pool);
}
