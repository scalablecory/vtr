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
#include <vtr/buffer/chain.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/buffer/shared.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/timer_heap.hpp>

#if __STDC_HOSTED__
#error "probe must be compiled freestanding"
#endif

namespace {
vtr::task<int> child() { co_return 1; }
vtr::task<void> parent(int* out) { *out = co_await child(); }
} // namespace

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
         static_cast<int>(from_slab.capacity());
}
