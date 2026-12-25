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
#include <utility>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/abandoned.hpp>
#include <vtr/gheap/heap.hpp>
#include <vtr/gheap/store.hpp>

namespace vtr::gheap {

// What a program's heap is made of. Both functions are called once, at its first use, with
// nothing else of this heap running: memory()'s object must live as long as the program, and
// keys() draws from the host's entropy source. Two more are optional: `options()`, a
// store_options, and `begun<Heap>()`, called once with the system_heap made of it as soon as
// that can be used, to register its before_fork and after_fork.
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
  // no thread. Bounded by its argument. The answer is for both kinds together: not `now` once
  // the caller has looked through its own heap and through as many as have no thread.
  static more collect(std::size_t segments = 2) noexcept {
    shared* const all = shared_.load(std::memory_order_acquire);
    if (all == nullptr)
      return more::none;
    heap_type* const mine = held();
    more left = mine != nullptr ? mine->look(segments) : all->store.purge(segments);
#if __STDC_HOSTED__
    // One stays first in the list until it has been looked through.
    node* const one = round_.heaps < all->abandoned.count() ? all->abandoned.pop() : nullptr;
    if (one != nullptr) {
      const more its = one->one.collect(segments);
      if (its == more::now) {
        all->abandoned.push_first(*one);
      } else {
        all->abandoned.push(*one);
        ++round_.heaps;
        round_.later = round_.later || its == more::later;
      }
    }
    if (left == more::now || round_.heaps < all->abandoned.count())
      return more::now;
    if (std::exchange(round_, {}).later)
      left = more::later;
#endif
    if (mine != nullptr && left != more::now)
      mine->end_round();
    return left;
  }
  // heap::give_back on the thread's or CPU's heap and on every one that has no thread. What
  // other threads' heaps could spare, only they can give.
  static void give_back() noexcept {
    shared* const all = shared_.load(std::memory_order_acquire);
    if (all == nullptr)
      return;
    if (heap_type* const mine = held())
      mine->give_back();
#if __STDC_HOSTED__
    // The list goes round in turn, and holds no more than were made.
    for (std::size_t left = all->heaps.load(std::memory_order_relaxed); left > 0; --left) {
      node* const one = all->abandoned.pop();
      if (one == nullptr)
        break;
      one->one.give_back();
      all->abandoned.push(*one);
    }
#endif
    all->store.purge_all(); // of a thread that has no heap
  }

  // Whether `block` is memory of this heap: any thread, any address, for a caller that also has
  // another allocator's blocks. Never true of memory that is not. True of every block that is
  // out, and of an address inside one, but for those of a large block beyond its first
  // segment's worth of bytes.
  [[nodiscard]] static bool owns(const void* block) noexcept
    requires(policy::hardening::checks)
  {
    const shared* const all = shared_.load(std::memory_order_acquire);
    return all != nullptr && all->store.owns(block);
  }

#if __STDC_HOSTED__
  // Around fork() in a program with threads, from System::begun on: the thread that forks calls
  // before_fork(), and then after_fork() in the parent and in the child (pthread_atfork). In
  // between no other thread holds a lock the child would wait for, and no allocation may be
  // made. The child has the forking thread's heap and those without a thread. The other
  // threads' stay as they were at that moment: their blocks can be freed, and nothing is
  // allocated from them again.
  static void before_fork() noexcept {
    shared& all = *shared_.load(std::memory_order_acquire);
    all.abandoned.lock();
    all.store.lock();
  }
  static void after_fork() noexcept {
    shared& all = *shared_.load(std::memory_order_acquire);
    all.store.unlock();
    all.abandoned.unlock();
  }
#endif

  // The bytes that this heap has from the system now: blocks, free memory that it keeps for
  // the next ones, and its own tables. It falls when memory goes back, not at each free.
  [[nodiscard]] static std::size_t footprint() noexcept {
    const store_stats now = stats().store;
    return now.held + now.overhead - now.returned;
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
      // From here on a call back into this heap finds it started.
      if constexpr (requires { System::template begun<system_heap>(); })
        System::template begun<system_heap>();
    }
    return all;
  }

#if __STDC_HOSTED__
  // The calling thread's heap if it has one already.
  static heap_type* held() noexcept { return mine_; }
  // The same, made or taken over if need be. nullptr when the thread is exiting, there is no
  // memory for one, or this very call is under way and has called back.
  static heap_type* current() noexcept {
    if (heap_type* const mine = mine_) [[likely]]
      return mine;
    return attach();
  }
  [[gnu::noinline]] static heap_type* attach() noexcept {
    if (barred_)
      return nullptr;
    barred_ = true;
    // The hook's first use registers its destructor, for which the C library allocates: from
    // here, when this heap is behind malloc. That call borrows a heap and gives it back.
    hook_.held = nullptr;
    node* const taken = take(*started());
    barred_ = false;
    if (taken == nullptr)
      return nullptr;
    hook_.held = taken;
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
      barred_ = true;
      mine_ = nullptr;
      if (held == nullptr)
        return;
      held->one.collect_all();
      started()->abandoned.push(*held);
    }
  };
  static inline constinit thread_local heap_type* mine_ = nullptr;
  // No heap may be attached: attach() is under way, or hook_ is gone.
  static inline constinit thread_local bool barred_ = false;
  static inline thread_local exit_hook hook_;
  // Of this thread's round of collect(): the heaps without a thread it has looked through, and
  // whether one of them has something for later.
  struct round {
    std::size_t heaps = 0;
    bool later = false;
  };
  static inline constinit thread_local round round_{};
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
