// The remote protocol in every interleaving of small scenarios with up to three preemptions,
// under the model checker (<vtr/testing/model.hpp>): the heap, the store and the list of
// abandoned heaps run unchanged over its atomics. The model is sequentially consistent;
// the memory orders are gheap_remote_test's and gheap_system_test's, under TSan.
#include "heap_fixture.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <memory>
#include <span>
#include <utility>
#include <vtr/gheap/abandoned.hpp>
#include <vtr/gheap/heap.hpp>
#include <vtr/testing/model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;
using vtr::testing::model::scheduler;

namespace {

struct model_sync {
  static constexpr bool is_concurrent = true;
  template <class T>
  using atomic = vtr::testing::model::atomic<T>;
  static void relax() { vtr::testing::model::spin_pause(); }
};
using policy = gheap::heap_policy<model_sync, gheap::hardened, gheap::small_shape>;

// The same addresses in every run, since the segment map's steps follow from them and the
// search replays its schedules: slots of one segment, the lowest free one first. ASan sees a
// touch of a run that went back.
class replay_provider {
public:
  static constexpr std::size_t slot = policy::shape.segment_bytes, slots = 32;
  replay_provider() = default;
  replay_provider(const replay_provider&) = delete;
  replay_provider& operator=(const replay_provider&) = delete;
  ~replay_provider() {
    if (used_ != 0)
      vtr::panic("a run never came back");
  }
  std::expected<std::span<std::byte>, alloc::alloc_error> allocate(std::size_t bytes,
                                                                   std::size_t align) noexcept {
    const std::uint64_t mask = mask_of(bytes);
    for (std::size_t at = 0; at + bytes / slot < slots; ++at)
      if (align <= slot && (used_ & mask << at) == 0) {
        used_ |= mask << at;
#if defined(VTR_MODEL_ASAN)
        __asan_unpoison_memory_region(memory_ + at * slot, bytes);
#endif
        return std::span<std::byte>(memory_ + at * slot, bytes);
      }
    return std::unexpected(alloc::alloc_error::out_of_memory);
  }
  std::expected<alloc::backed_run, alloc::alloc_error>
  allocate_huge(std::size_t bytes, std::size_t align, std::size_t) noexcept {
    const auto run = allocate(bytes, align);
    if (!run)
      return std::unexpected(run.error());
    return alloc::backed_run{*run, page_size()};
  }
  void deallocate(std::span<std::byte> run, std::size_t) noexcept {
    const std::uint64_t mask = mask_of(run.size())
                               << (static_cast<std::size_t>(run.data() - memory_) / slot);
    if ((used_ & mask) != mask)
      vtr::panic("a run came back twice");
    used_ &= ~mask;
#if defined(VTR_MODEL_ASAN)
    __asan_poison_memory_region(run.data(), run.size());
#endif
  }
  static bool decommit(std::span<std::byte>) noexcept { return false; }
  static std::size_t page_size() noexcept { return 4096; }
  static alloc::page_size_set page_sizes() noexcept { return alloc::page_size_set{4096}; }

private:
  static std::uint64_t mask_of(std::size_t bytes) noexcept {
    return (std::uint64_t{1} << (bytes + slot - 1) / slot) - 1;
  }
  alignas(slot) static inline std::byte memory_[slots * slot];
  std::uint64_t used_ = 0; // a bit for each slot
};
static_assert(alloc::paging_provider<replay_provider>);

using store_type = gheap::segment_store<replay_provider, policy>;
using heap_type = gheap::heap<store_type>;
constexpr std::size_t half_page = 2048; // two blocks a page

struct node {
  explicit node(store_type& store) : heap(store) {}
  heap_type heap;
  node* next_abandoned = nullptr;
};

// One heap that owns the blocks and two that free them, over one store.
struct world {
  replay_provider provider;
  store_type store{provider, test_seed<policy>()};
  node owner{store};
  heap_type first{store}, second{store};
  gheap::abandoned_list<model_sync, node> abandoned;
};

// Whether `heap` holds `blocks` blocks and is whole; then takes the given ones back.
template <class... Blocks>
bool settles(heap_type& heap, std::size_t blocks, Blocks*... out) {
  heap.collect_all();
  const bool right = heap.stats().blocks == blocks && heap.inconsistency() == nullptr;
  if (right)
    (heap.deallocate(out), ...);
  else // its destructor would panic before the check is reported
    std::printf("  %zu blocks out, %zu expected\n", heap.stats().blocks, blocks);
  return right;
}

// Every schedule, but under a sanitizer, where a fiber switch costs many times more, only the
// first ones: still all of them where a page goes back while another thread frees to it.
#if defined(VTR_MODEL_ASAN) || defined(VTR_MODEL_TSAN)
constexpr std::uint64_t max_runs = 4000;
constexpr bool all_of_them = false;
#else
constexpr std::uint64_t max_runs = 2'000'000;
constexpr bool all_of_them = true;
#endif

template <class Body>
void holds_in_every_schedule(std::uint64_t at_least, Body body) {
  scheduler search;
  bool violation = false;
  const std::uint64_t runs = search.explore(body, max_runs, &violation);
  std::printf("  %llu schedules\n", static_cast<unsigned long long>(runs));
  CHECK(!violation);
  CHECK(runs >= at_least); // the threads did meet
  if (all_of_them)
    CHECK(runs < max_runs);
}

} // namespace

TEST_CASE("gheap model: two heaps free to a page while its owner allocates from it") {
  holds_in_every_schedule(1000, [](scheduler& threads) {
    auto all = std::make_shared<world>();
    void* const a = all->owner.heap.allocate(half_page);
    void* const b = all->owner.heap.allocate(half_page);
    auto taken = std::make_shared<std::array<void*, 2>>();
    threads.spawn([=] {
      all->first.deallocate(a);
      all->first.flush();
    });
    threads.spawn([=] {
      all->second.deallocate(b);
      all->second.flush();
    });
    threads.spawn([=] {
      for (void*& block : *taken) {
        block = all->owner.heap.allocate(half_page);
        std::memset(block, 0x5a, half_page);
      }
    });
    return [=] {
      return (*taken)[0] != (*taken)[1] && settles(all->owner.heap, 2, (*taken)[0], (*taken)[1]);
    };
  });
}

TEST_CASE("gheap model: a page may go back as soon as its last block was freed elsewhere") {
  holds_in_every_schedule(100, [](scheduler& threads) {
    auto all = std::make_shared<world>();
    void* const a = all->owner.heap.allocate(half_page);
    void* const b = all->owner.heap.allocate(half_page);
    threads.spawn([=] {
      all->first.deallocate(a);
      all->first.deallocate(b); // a page's worth: the chain goes over here
    });
    threads.spawn([=] {
      for (int i = 0; i < 2; ++i) {
        all->owner.heap.collect_all();
        all->store.purge(1); // to the C library: a touch after this is ASan's to see
      }
    });
    return [=] {
      const bool right = settles(all->owner.heap, 0);
      return right && all->owner.heap.stats().segments == 0;
    };
  });
}

TEST_CASE("gheap model: a heap is abandoned and taken over while another frees to it") {
  holds_in_every_schedule(1000, [](scheduler& threads) {
    auto all = std::make_shared<world>();
    void* const a = all->owner.heap.allocate(half_page);
    void* const b = all->owner.heap.allocate(half_page);
    auto taken = std::make_shared<std::pair<node*, void*>>();
    threads.spawn([=] { // the thread that exits
      all->owner.heap.deallocate(b);
      all->abandoned.push(all->owner);
    });
    threads.spawn([=] {
      all->first.deallocate(a);
      all->first.flush();
    });
    threads.spawn([=] { // the thread that takes over
      taken->first = all->abandoned.pop();
      if (taken->first != nullptr)
        taken->second = taken->first->heap.allocate(half_page);
    });
    return [=] {
      node* const mine = taken->first != nullptr ? taken->first : all->abandoned.pop();
      return mine == &all->owner && all->abandoned.pop() == nullptr &&
             (taken->second != nullptr ? settles(mine->heap, 1, taken->second)
                                       : settles(mine->heap, 0));
    };
  });
}

TEST_CASE("gheap model: an abandoned heap is taken over by one of two, and given up again") {
  holds_in_every_schedule(1000, [](scheduler& threads) {
    auto all = std::make_shared<world>();
    void* const a = all->owner.heap.allocate(half_page);
    all->abandoned.push(all->owner);
    auto turns = std::make_shared<int>(0);
    for (int i = 0; i < 2; ++i)
      threads.spawn([=] { // as collect() visits one, and a thread that is exiting borrows one
        if (node* const mine = all->abandoned.pop()) {
          void* const block = mine->heap.allocate(half_page);
          mine->heap.deallocate(block);
          ++*turns;
          all->abandoned.push(*mine);
        }
      });
    threads.spawn([=] {
      all->first.deallocate(a);
      all->first.flush();
    });
    return [=] {
      node* const mine = all->abandoned.pop();
      return *turns >= 1 && mine == &all->owner && all->abandoned.pop() == nullptr &&
             settles(mine->heap, 0);
    };
  });
}

TEST_CASE("gheap model: the lock of what heaps share lets one in at a time") {
  holds_in_every_schedule(10, [](scheduler& threads) {
    struct state {
      gheap::spin_lock<model_sync> lock;
      int inside = 0, met = 0;
    };
    auto all = std::make_shared<state>();
    for (int i = 0; i < 2; ++i)
      threads.spawn([=] {
        const gheap::lock_guard hold(all->lock);
        all->met += all->inside++;
        vtr::testing::model::step(); // the other may run here
        --all->inside;
      });
    return [=] { return all->met == 0; };
  });
}

TEST_CASE("gheap model: heaps take and give back segments of one store at the same time") {
  holds_in_every_schedule(100, [](scheduler& threads) {
    auto all = std::make_shared<world>();
    auto blocks = std::make_shared<std::array<void*, 2>>();
    threads.spawn([=] { (*blocks)[0] = all->first.allocate(100); });
    threads.spawn([=] {
      void* const large = all->second.allocate(policy::shape.segment_bytes);
      all->second.deallocate(large);
      (*blocks)[1] = all->second.allocate(100);
    });
    return [=] {
      return (*blocks)[0] != nullptr && (*blocks)[1] != nullptr &&
             all->store.stats().segments == 2 && all->store.stats().large_blocks == 0 &&
             settles(all->first, 1, (*blocks)[0]) && settles(all->second, 1, (*blocks)[1]);
    };
  });
}
