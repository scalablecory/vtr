// The heap a program shares (decision 0205 items 7, 9 and 10): one heap (heap.hpp) for each
// thread when hosted, for each CPU without an operating system, over one store. An allocator
// with no state: any object of the type is the same heap, and its functions are static.
//
// Hosted, a thread's heap is made at its first call here. When the thread exits its heap is given
// up as it is, blocks out included, and the next thread that needs one takes it over. collect() on
// any thread also looks after one such heap a call; without collect(), what other threads free to
// one waits for its next owner. So there are at most as many heaps as there were threads at a time,
// and one more for each of them that was in collect() just then. A thread that is exiting (its
// thread_local destructors run in any order) may still allocate, on a heap it takes for the one
// call, and free.
//
// Without an operating system the CPU's heap is found by vtr_cpu_index() (pool.hpp), and a
// CPU that never allocates or frees has none. Code that can be preempted by another task on
// its CPU in the middle of a call must not use it; nor may an interrupt handler.
//
// Nothing here is ever destroyed: blocks may be out until the program ends.
#pragma once

#include <atomic>
#include <concepts>
#include <cstddef>
#include <new>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/abandoned.hpp>
#include <vtr/gheap/heap.hpp>
#include <vtr/gheap/store.hpp>

namespace vtr::gheap {

// What a program's heap is made of. Both functions are called once, at its first use, with
// nothing else of this heap running: memory()'s object must live as long as the program, and
// keys() draws from the host's entropy source. `options()`, a store_options, is optional.
template <class S>
concept heap_system = alloc::paging_provider<typename S::provider> &&
                      requires { typename S::policy::sync; } && requires {
                        { S::memory() } noexcept -> std::same_as<typename S::provider&>;
                        { S::keys() } noexcept -> std::same_as<typename S::policy::hardening::seed>;
                      };

// What a system heap holds.
struct system_heap_stats {
  store_stats store;
  std::size_t heaps = 0; // made since the start, those without a thread included
};

// The program's heap of one System (the top of this file). Another System is another heap.
template <heap_system System>
class system_heap {
public:
  using policy = typename System::policy;
  using sync = typename policy::sync;
  using store_type = segment_store<typename System::provider, policy>;
  using heap_type = heap<store_type>;
  static_assert(sync::is_concurrent || (!__STDC_HOSTED__ && VTR_ALLOC_MAX_CPUS == 1),
                "a heap for each thread or CPU needs alloc::concurrent");

  // As heap's; nullptr too when there is no memory for the thread's own heap.
  [[nodiscard]] static void* allocate(std::size_t bytes,
                                      std::size_t align = alloc::natural) noexcept {
    if (heap_type* const mine = current()) [[likely]]
      return mine->allocate(bytes, align);
    return borrow([=](heap_type& any) noexcept { return any.allocate(bytes, align); });
  }
  template <std::size_t Size, std::size_t Align = alloc::natural>
  [[nodiscard]] static void* allocate() noexcept {
    if (heap_type* const mine = current()) [[likely]]
      return mine->template allocate<Size, Align>();
    return borrow([](heap_type& any) noexcept { return any.template allocate<Size, Align>(); });
  }
  static void deallocate(void* block) noexcept {
    if (heap_type* const mine = current()) [[likely]]
      return mine->deallocate(block);
    if constexpr (sync::is_concurrent)
      if (block != nullptr)
        heap_type::deallocate_unowned(started()->store, block);
  }
  static void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    if (heap_type* const mine = current()) [[likely]]
      return mine->deallocate(block, bytes, align);
    if constexpr (sync::is_concurrent)
      if (block != nullptr)
        heap_type::deallocate_unowned(started()->store, block, bytes, align);
  }
  template <std::size_t Size, std::size_t Align = alloc::natural>
  static void deallocate(void* block) noexcept {
    deallocate(block, Size, Align);
  }
  [[nodiscard]] static std::size_t usable_size(const void* block) noexcept {
    return heap_type::usable_size(started()->store, block);
  }
  [[nodiscard]] static void* reallocate(void* block, std::size_t bytes,
                                        std::size_t align = alloc::natural) noexcept {
    if (heap_type* const mine = current()) [[likely]]
      return mine->reallocate(block, bytes, align);
    return borrow([=](heap_type& any) noexcept { return any.reallocate(block, bytes, align); });
  }

  // For the thread's or CPU's idle point: heap::collect on its heap, and on one heap that has
  // no thread. Whether either found something to do. Bounded by its argument.
  static bool collect(std::size_t segments = 2) noexcept {
    shared* const all = shared_.load(std::memory_order_acquire);
    if (all == nullptr)
      return false;
    bool found = false;
    if (heap_type* const mine = held())
      found = mine->collect(segments);
#if __STDC_HOSTED__
    if (node* const left = all->abandoned.pop()) {
      found = left->one.collect(segments) || found;
      all->abandoned.push(*left);
    }
#endif
    return found;
  }

  [[nodiscard]] static system_heap_stats stats() noexcept {
    const shared* const all = shared_.load(std::memory_order_acquire);
    if (all == nullptr)
      return {};
    return {.store = all->store.stats(), .heaps = all->heaps.load(std::memory_order_relaxed)};
  }

private:
  struct node {
    explicit node(store_type& store) noexcept : one(store) {}
    heap_type one;
    node* next_abandoned = nullptr;
  };
  struct shared {
    shared(typename System::provider& memory, typename policy::hardening::seed keys,
           store_options options) noexcept
        : store(memory, keys, options) {}
    store_type store;
    abandoned_list<sync, node> abandoned;
    typename sync::template atomic<std::size_t> heaps{0};
  };

  // What all share, made at the first call.
  static shared* started() noexcept {
    if (shared* const all = shared_.load(std::memory_order_acquire)) [[likely]]
      return all;
    return start();
  }
  [[gnu::noinline]] static shared* start() noexcept {
    const lock_guard hold(starting_);
    shared* all = shared_.load(std::memory_order_relaxed);
    if (all == nullptr) {
      store_options options{};
      if constexpr (requires { System::options(); })
        options = System::options();
      all = ::new (static_cast<void*>(shared_memory_))
          shared(System::memory(), System::keys(), options);
      shared_.store(all, std::memory_order_release);
    }
    return all;
  }

#if __STDC_HOSTED__
  // The calling thread's heap if it has one already.
  static heap_type* held() noexcept { return mine_; }
  // The same, made or taken over if need be. nullptr when the thread is exiting, or there is
  // no memory for one.
  static heap_type* current() noexcept {
    if (heap_type* const mine = mine_) [[likely]]
      return mine;
    return attach();
  }
  [[gnu::noinline]] static heap_type* attach() noexcept {
    if (exited_)
      return nullptr;
    node* const taken = take(*started());
    if (taken == nullptr)
      return nullptr;
    hook_.held = taken; // its first use registers its destructor
    mine_ = &taken->one;
    return mine_;
  }
  // A heap without a thread, or a new one, or nullptr.
  static node* take(shared& all) noexcept {
    if (node* const left = all.abandoned.pop())
      return left;
    std::byte* const memory = all.store.allocate_permanent(sizeof(node));
    if (memory == nullptr)
      return nullptr;
    all.heaps.fetch_add(1, std::memory_order_relaxed);
    return ::new (static_cast<void*>(memory)) node(all.store);
  }
  // Calls `work` on a heap taken for the call: nullptr when there is none to be had.
  template <class F>
  [[gnu::noinline]] static void* borrow(F work) noexcept {
    shared& all = *started();
    node* const taken = take(all);
    if (taken == nullptr)
      return nullptr;
    void* const block = work(taken->one);
    taken->one.flush();
    all.abandoned.push(*taken);
    return block;
  }

  struct exit_hook {
    node* held = nullptr;
    constexpr exit_hook() noexcept = default;
    exit_hook(const exit_hook&) = delete;
    exit_hook& operator=(const exit_hook&) = delete;
    ~exit_hook() {
      exited_ = true;
      mine_ = nullptr;
      if (held == nullptr)
        return;
      held->one.collect_all();
      started()->abandoned.push(*held);
    }
  };
  static inline constinit thread_local heap_type* mine_ = nullptr;
  static inline constinit thread_local bool exited_ = false; // hook_ is gone
  static inline thread_local exit_hook hook_;
#else
  static heap_type*& slot() noexcept {
#if VTR_ALLOC_MAX_CPUS == 1
    return heaps_[0];
#else
    const unsigned cpu = vtr_cpu_index();
    VTR_ASSERT(cpu < VTR_ALLOC_MAX_CPUS);
    return heaps_[cpu];
#endif
  }
  static heap_type* held() noexcept { return slot(); }
  static heap_type* current() noexcept {
    if (heap_type* const mine = slot()) [[likely]]
      return mine;
    return attach();
  }
  [[gnu::noinline]] static heap_type* attach() noexcept {
    heap_type*& mine = slot();
    shared& all = *started();
    all.heaps.fetch_add(1, std::memory_order_relaxed);
    mine = ::new (static_cast<void*>(heap_memory_[&mine - heaps_])) heap_type(all.store);
    return mine;
  }
  // Never called: every CPU has a heap.
  template <class F>
  static void* borrow(F) noexcept {
    return nullptr;
  }
  static inline constinit heap_type* heaps_[VTR_ALLOC_MAX_CPUS] = {}; // each its CPU's alone
  alignas(heap_type) static inline constinit std::byte
      heap_memory_[VTR_ALLOC_MAX_CPUS][sizeof(heap_type)] = {};
#endif

  static inline constinit typename sync::template atomic<shared*> shared_{nullptr};
  static inline constinit spin_lock<sync> starting_{};
  alignas(shared) static inline constinit std::byte shared_memory_[sizeof(shared)] = {};
};

} // namespace vtr::gheap
