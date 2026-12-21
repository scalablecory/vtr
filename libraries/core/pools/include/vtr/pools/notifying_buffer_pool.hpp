// Statically selected buffer sources publishing owner-core release notifications.
// Notifier::operator()() is noexcept and queues observation; it must never resume a
// coroutine inline. Notifier and its executor outlive pools, pending waits and leases.
// Every acquisition, including through buffer_pool&, retains the selected release
// callback. Access and release occur on the source's owning core. Ordinary pools do
// not include this header, retain their types, and carry no notification state.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr {

// Fixed caller storage with selected release notification. Memory outlives the pool;
// all delivered leases are returned before destruction, as for buffer_pool.
template <class Notifier>
class notifying_buffer_pool : public buffer_pool {
public:
  notifying_buffer_pool(std::span<std::byte> memory, std::uint32_t buffer_size, std::uint32_t count,
                        Notifier notify) noexcept
      : buffer_pool(buffer_size, nullptr, &released), notify_(std::move(notify)) {
    static_assert(noexcept(notify_()));
    VTR_ASSERT(memory.size() >= memory_required(buffer_size, count));
    const auto address = reinterpret_cast<std::uintptr_t>(memory.data());
    const auto padding = (alignment - address % alignment) % alignment;
    first_ = memory.data() + padding;
    states_ = reinterpret_cast<std::uint8_t*>(first_ + std::size_t{stride_} * count);
    count_ = count;
    for (std::uint32_t i = count; i-- > 0;) {
      states_[i] = free_state;
      push(first_ + std::size_t{stride_} * i, states_ + i, this);
    }
    stats_.reserved_bytes = stats_.cached_bytes = std::size_t{size_} * count;
  }
  // Publish external resource recovery on the owner core; no acquisition is performed.
  void notify_recovery() noexcept { notify_(); }

private:
  static void released(void* ctx, std::byte* storage) noexcept {
    auto& self = *static_cast<notifying_buffer_pool*>(ctx);
    const auto offset =
        reinterpret_cast<std::uintptr_t>(storage) - reinterpret_cast<std::uintptr_t>(self.first_);
    VTR_ASSERT(offset < std::size_t{self.stride_} * self.count_);
    VTR_ASSERT(offset % self.stride_ == 0);
    auto& state = self.states_[offset / self.stride_];
    VTR_ASSERT(state == leased_state);
    state = free_state;
    self.stats_.live_bytes -= self.size_;
    self.stats_.cached_bytes += self.size_;
    self.push(storage, &state, &self);
    self.notify_();
  }
  [[no_unique_address]] Notifier notify_; // selected owner-core publication policy
  std::byte* first_;                      // aligned start of caller-owned buffers
  std::uint8_t* states_;                  // checked ownership state per buffer
};

// Inline fixed storage for a selected release policy.
template <std::uint32_t Size, std::uint32_t Count, class Notifier>
class notifying_fixed_buffer_pool : public notifying_buffer_pool<Notifier> {
public:
  explicit notifying_fixed_buffer_pool(Notifier notify) noexcept
      : notifying_buffer_pool<Notifier>(memory_, Size, Count, std::move(notify)) {}

private:
  alignas(64) std::byte memory_[buffer_pool::memory_required(Size, Count)];
};

// Existing paged allocation and slab return policy with selected notification.
// A refusing allocator's external recovery requires notify_recovery(), even if no
// leases are live. Allocator, notifier and executor outlive the source and its leases.
template <class Notifier, alloc::allocator A = alloc::pages>
class notifying_paged_buffer_pool : public paged_buffer_pool<A> {
  using base = paged_buffer_pool<A>;

public:
  explicit notifying_paged_buffer_pool(std::uint32_t buffer_size, Notifier notify,
                                       A source = A{}) noexcept
      : base(buffer_size, source, &released), notify_(std::move(notify)) {
    static_assert(noexcept(notify_()));
  }
  void notify_recovery() noexcept { notify_(); }

private:
  static void released(void* ctx, std::byte* storage) noexcept {
    auto& self = static_cast<notifying_paged_buffer_pool&>(base::release_owner(ctx));
    base::release(ctx, storage); // may return the slab containing ctx
    self.notify_();
  }
  [[no_unique_address]] Notifier notify_; // selected owner-core publication policy
};

} // namespace vtr
