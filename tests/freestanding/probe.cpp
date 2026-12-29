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
#include <vtr/coro/when_all_range.hpp>
#include <vtr/exec/callback.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/fmath/single.hpp>
#include <vtr/fmath/statistics.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/within.hpp>
#include <vtr/linalg/fit.hpp>
#include <vtr/parse/feeder.hpp>
#include <vtr/parse/word.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/text.hpp>
#include <vtr/time/timer_heap.hpp>
#include <vtr/time/timer_queue.hpp>
#include <vtr/wide/text.hpp>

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
  std::array<vtr::task<void>, 3> row;
  std::array<int, 3> seen{};
  for (std::size_t i = 0; i < 3; ++i)
    row[i] = parent(&seen[i]);
  co_await vtr::when_all(std::span(row));
  const int agreed = co_await agrees(ex);
  co_return here + there + int(first.index) + int(answer.index) + in_time + noted + one + two +
      seen[0] + seen[2] + agreed;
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
// Lines with two bytes at each end, by a parser with a `step`.
struct line_parser {
  static constexpr std::size_t lookahead = 2;
  vtr::parse::decision step(vtr::parse::cursor& text, auto& sink) {
    if (const auto part = text.until(vtr::parse::any_of<'\r'>); !part.empty()) {
      sink(part);
      return word.add(part) ? vtr::parse::decision::next : vtr::parse::decision::failed;
    }
    if (!text.has(2))
      return vtr::parse::decision::need_more;
    text.skip(2);
    word.clear();
    return vtr::parse::decision::done;
  }
  bool finish(auto&) { return word.empty(); }
  vtr::parse::word<8> word;
};
template <class Feeder>
int bytes_fed(Feeder& feeder) {
  int bytes = 0;
  auto count = [&](std::span<const char> part) { bytes += static_cast<int>(part.size()); };
  for (const std::string_view text : {std::string_view("abc\r"), std::string_view("\nd")}) {
    std::span<const char> piece = text;
    while (feeder.feed(piece, count) == vtr::parse::status::done) {
    }
  }
  if constexpr (requires { feeder.finish(count); })
    bytes += feeder.finish(count) == vtr::parse::status::done;
  return bytes;
}
int bytes_fed() {
  static vtr::parse::feeder<pair_kernel, 2> pairs;
  static vtr::parse::feeder<line_parser> lines;
  return bytes_fed(pairs) + bytes_fed(lines);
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

// A wide number from a text, back to one, and into a register.
extern "C" std::size_t vtr_freestanding_wide(const char* digits, std::size_t size) {
  const auto typed = vtr::wide::from_text<vtr::wide::int256>({digits, size});
  if (!typed)
    return 0;
  return vtr::wide::text(*typed).size() + vtr::wide::to<std::uint32_t>(*typed).value_or(0);
}

// The three fits, each from points that come one at a time.
extern "C" double vtr_freestanding_fit(const double* points, std::size_t count) {
  vtr::linalg::line_fitter line({.typical_miss_below = 2.0});
  vtr::linalg::polynomial_fitter<2> curve;
  vtr::linalg::linear_fitter<2> mixture({.through_zero = true});
  for (std::size_t i = 0; i + 3 <= count; i += 3) {
    line.add(points[i], points[i + 1]);
    curve.add(points[i], points[i + 1], points[i + 2]);
    mixture.add({points[i], points[i + 1]}, points[i + 2]);
  }
  const auto straight = line.fit();
  const auto bent = curve.fit();
  const auto mixed = mixture.fit();
  return straight && bent && mixed ? (*straight)(1) + bent->coefficient(2) + (*mixed)(1, 2) : 0.0;
}

// Every function for float, and the two answers of statistics.
extern "C" float vtr_freestanding_single(float x, float y) {
  namespace m = vtr::fmath;
  const float roots = m::sqrtf(x) + m::cbrtf(x) + m::hypotf(x, y);
  const float powers = m::expf(x) + m::expm1f(x) + m::powf(x, y);
  const float logs = m::logf(x) + m::log1pf(x);
  const float circle = m::sinf(x) + m::cosf(x) + m::tanf(x);
  return roots + powers + logs + circle + m::asinf(x) + m::acosf(x) + m::atanf(x) + m::atan2f(y, x);
}
extern "C" double vtr_freestanding_statistics(const unsigned (&counts)[4]) {
  const auto luck = vtr::fmath::chi2_test(counts, {9, 3, 3, 1});
  const auto share = vtr::fmath::share_interval(counts[0], counts[1]);
  return luck && share ? luck->p_value + share->from + vtr::fmath::tan(share->to) : 0.0;
}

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
