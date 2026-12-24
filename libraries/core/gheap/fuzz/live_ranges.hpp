// The heap against a model of what is out: a map of address ranges, each with the bytes its
// caller wrote. An input is a list of calls on one store and up to three threads' heaps, one
// thread's call after another's (what two threads do at once is gheap_model_test's and
// ThreadSanitizer's). Whatever the calls, the first thing below that does not hold panics:
//   - a block lies in memory the provider has out, touches no other block, is as aligned and
//     as large as asked, and holds what its caller last wrote whenever it is looked at;
//   - a request is refused only when the provider refused one, or nobody could serve it, and
//     a refused reallocation leaves its block alone;
//   - every heap's lists and counts agree with each other, and with the model once no free is
//     under way; the store's figures agree with the provider's;
//   - when everything is freed, everything is back with the provider.
//
// The input: a byte for the policy (its low three bits: sync, hardening, shape), one for the
// provider and the store's options, then calls (enum op), each a byte and its arguments.
// fuzz/seeds.py writes inputs in this format: change both.
#pragma once

#include "../tests/recording_provider.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <type_traits>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/abandoned.hpp>
#include <vtr/gheap/heap.hpp>

namespace gheap_fuzz {

using namespace vtr;
using gheap_test::recording_provider;

// One call of the input; a byte's value modulo `count`.
enum class op : std::uint8_t {
  allocate,       // thread, size (2), align
  allocate_fixed, // thread, which: the size a template argument
  free,           // thread, block
  free_sized,     // thread, block
  free_unowned,   // block, whether with the size
  reallocate,     // thread, block, size (2), align
  collect,        // thread, segments
  collect_all,    // thread
  flush,          // thread
  thread_exit,    // thread: its heap is abandoned
  adopt,          // thread: it takes an abandoned heap, or a new one
  rebuild,        // thread: a heap with no block out is destroyed, another made in its place
  purge,          // runs
  wait,           // time, in units of 64 ms
  refuse,         // the provider grants so many runs more, then none
  serve,          // it grants again
  settle,         // every free under way is finished; the counts must be the model's
  null,           // thread: null and impossible arguments
  allocate_many,  // thread, size (2), how many: natural alignment
  free_many,      // thread, block, how many from there on, in address order
  give_back,      // thread
  count
};

// Bytes of the input, zeros past its end.
class reader {
public:
  explicit reader(std::span<const std::uint8_t> input) noexcept : left_(input) {}
  [[nodiscard]] bool done() const noexcept { return left_.empty(); }
  std::uint8_t byte() noexcept {
    if (left_.empty())
      return 0;
    const std::uint8_t first = left_.front();
    left_ = left_.subspan(1);
    return first;
  }
  // A power of two (to 4 MiB) and 11 bits of what lies between it and the next, the last value
  // one byte less than the next; the exponents past that are sizes nobody can serve, and
  // small ones, which have the most blocks to a page.
  std::size_t size() noexcept {
    const unsigned high = byte(), low = byte();
    const unsigned exponent = high >> 3;
    const std::size_t part = (high & 7) << 8 | low;
    if (exponent == 23)
      return SIZE_MAX - part;
    if (exponent == 24)
      return alloc::max_request + part;
    if (exponent > 24)
      return part;
    const std::size_t base = std::size_t{1} << exponent;
    return part == 2047 ? 2 * base - 1 : base + ((part * base) >> 11);
  }
  // Natural half of the time, else 1 to 4 MiB; 0x7f is no power of two.
  std::size_t align() noexcept {
    const std::uint8_t which = byte();
    if (which == 0x7f)
      return 48;
    return which < 128 ? alloc::natural : std::size_t{1} << (which % 23);
  }

private:
  std::span<const std::uint8_t> left_;
};

// What a run did, for a test to see that its inputs reach what they are meant to.
struct summary {
  std::size_t calls = 0;
  std::size_t requests = 0; // of the provider
  std::size_t refused = 0;  // allocations and reallocations that got nullptr
  std::size_t adopted = 0;
  std::size_t remote = 0; // blocks freed by another heap than theirs, or by none
};

[[noreturn]] inline void wrong(const char* what) { vtr::panic(what); }
inline void must(bool holds, const char* what) {
  if (!holds) [[unlikely]]
    wrong(what);
}

template <class Policy>
class differential {
  using store_type = gheap::segment_store<recording_provider, Policy>;
  using heap_type = gheap::heap<store_type>;
  static constexpr bool concurrent = Policy::sync::is_concurrent;
  static constexpr std::size_t segment_bytes = Policy::shape.segment_bytes;
  static constexpr std::size_t threads = concurrent ? 3 : 1;
  static constexpr std::size_t live_limit = std::size_t{16} << 20;
  static constexpr std::size_t blocks_limit = 4096;

  // As system_heap's: a heap and its place in the list of those without a thread.
  struct node {
    explicit node(store_type& store) noexcept : one(store) {}
    heap_type one;
    node* next_abandoned = nullptr;
  };
  struct block {
    std::size_t bytes = 0, align = 0;
    std::size_t usable = 0;
    const node* owner = nullptr; // whose segment it is in; none for a large one
    std::uint8_t stamp = 0;
  };
  using live = std::map<std::byte*, block>;

public:
  differential(std::uint8_t options, std::size_t refuse_one)
      : store_(provider_, gheap_test::test_seed<Policy>(), options_of(options)) {
    gheap_test::test_clock::now = 0;
    provider_.refuse_one = refuse_one;
    provider_.refuse_huge = (options & 1) != 0;
    provider_.take_pages = (options & 2) == 0;
    if ((options & 4) != 0)
      provider_.sizes = alloc::page_size_set{recording_provider::base_page};
    for (node*& mine : mine_)
      mine = make_node();
  }

  summary run(reader& in) {
    while (!in.done()) {
      call(in);
      // A walk of everything: at first after every call, then now and then.
      if (++done_.calls < 256 || done_.calls % 32 == 0)
        check_books();
    }
    finish();
    done_.requests = provider_.requests;
    return done_;
  }

private:
  static gheap::store_options options_of(std::uint8_t bits) noexcept {
    gheap::store_options options;
    if ((bits & 8) != 0)
      options.cache_bytes = 3 * segment_bytes;
    if ((bits & 16) != 0)
      options.memory_target = 2 * segment_bytes;
    if ((bits & 32) != 0)
      options.purge_delay_ms = 0;
    return options;
  }
  node* make_node() {
    nodes_.push_back(std::make_unique<node>(store_));
    return nodes_.back().get();
  }
  // A heap without a thread, or a new one: what a thread that has none works with.
  node* take_node() {
    if (node* const left = abandoned_.pop()) {
      ++done_.adopted;
      return left;
    }
    return make_node();
  }

  // ---- the bytes of a block

  // The offsets looked at: all of a small block, the ends of a large one and a few in each of
  // the heap's pages it lies in, since no less than that is wrongly given back or handed out.
  template <class F>
  static void each_offset(std::size_t bytes, F look) {
    const std::size_t whole = bytes < 256 ? bytes : 64;
    for (std::size_t at = 0; at < whole; ++at)
      look(at);
    if (whole == bytes)
      return;
    for (std::size_t at = whole; at < bytes - 64; at += bytes < 64 * 509 ? 509 : bytes / 64)
      look(at);
    for (std::size_t at = bytes - 64; at < bytes; ++at)
      look(at);
  }
  static std::byte written(std::uint8_t stamp, std::size_t at) noexcept {
    return static_cast<std::byte>((stamp + at * 31 + (at >> 12)) | 1); // never 0
  }
  static void fill(std::byte* at, const block& one) {
    each_offset(one.usable, [&](std::size_t i) { at[i] = written(one.stamp, i); });
  }
  static void check_bytes(const std::byte* at, const block& one) {
    each_offset(one.usable, [&](std::size_t i) {
      must(at[i] == written(one.stamp, i), "gheap fuzz: a block's bytes changed");
    });
  }
  // After a reallocation: the first `bytes` of what `old` held, wherever they are now.
  static void check_moved(const std::byte* at, const block& old, std::size_t bytes) {
    each_offset(old.usable, [&](std::size_t i) {
      must(i >= bytes || at[i] == written(old.stamp, i),
           "gheap fuzz: a reallocation lost the block's bytes");
    });
  }

  // ---- the model

  void add(std::byte* at, std::size_t bytes, std::size_t align, const node* from) {
    const std::size_t usable = heap_type::usable_size(store_, at);
    must(usable >= bytes, "gheap fuzz: a block smaller than asked for");
    must(reinterpret_cast<std::uintptr_t>(at) % alloc::resolve_alignment(bytes, align) == 0,
         "gheap fuzz: a block not aligned as asked for");
    must(provider_.backs(at, usable), "gheap fuzz: a block outside the provider's memory");
    const auto after = blocks_.lower_bound(at);
    must(after == blocks_.end() || at + usable <= after->first, "gheap fuzz: two blocks overlap");
    must(after == blocks_.begin() ||
             std::prev(after)->first + std::prev(after)->second.usable <= at,
         "gheap fuzz: two blocks overlap");
    const bool large = reinterpret_cast<std::uintptr_t>(at) % segment_bytes == 0;
    const block one{bytes, align, usable, large ? nullptr : from, ++stamp_};
    fill(at, one);
    blocks_.emplace_hint(after, at, one);
    live_bytes_ += usable;
  }
  typename live::iterator pick(std::uint8_t which) {
    return std::next(blocks_.begin(), static_cast<std::ptrdiff_t>(which * blocks_.size() / 256));
  }
  // Its bytes checked, out of the model and about to be freed.
  std::pair<std::byte*, block> remove(typename live::iterator at) {
    const std::pair<std::byte*, block> one = *at;
    check_bytes(one.first, one.second);
    live_bytes_ -= one.second.usable;
    blocks_.erase(at);
    return one;
  }
  [[nodiscard]] std::size_t owned_by(const node& heap) const {
    return static_cast<std::size_t>(
        std::ranges::count_if(blocks_, [&](const auto& one) { return one.second.owner == &heap; }));
  }

  // Whether nullptr is an answer to a request, given the provider's refusals before it.
  void check_refusal(std::size_t bytes, std::size_t align, std::size_t refused_before) {
    ++done_.refused;
    must(!alloc::valid_alignment(align) || bytes > alloc::max_request ||
             provider_.refused > refused_before,
         "gheap fuzz: a request refused though the provider had memory");
    check_books(); // a refusal leaves everything as it was
  }

  // ---- the calls

  // `work` on the thread's heap; for one without, on a heap taken for the call.
  template <class F>
  void with_heap(std::size_t thread, F work) {
    if (node* const mine = mine_[thread])
      return work(*mine);
    node* const taken = take_node();
    work(*taken);
    taken->one.flush();
    abandoned_.push(*taken);
  }

  template <class F>
  void allocate(std::size_t thread, std::size_t bytes, std::size_t align, F how) {
    if (blocks_.size() >= blocks_limit || (bytes < live_limit && live_bytes_ + bytes > live_limit))
      return;
    with_heap(thread, [&](node& heap) {
      const std::size_t refused = provider_.refused;
      auto* const at = static_cast<std::byte*>(how(heap.one));
      if (at == nullptr)
        return check_refusal(bytes, align, refused);
      must(alloc::valid_alignment(align) && bytes <= alloc::max_request,
           "gheap fuzz: an impossible request served");
      add(at, bytes, align, &heap);
    });
  }
  void allocate_plain(std::size_t thread, std::size_t bytes, std::size_t align) {
    allocate(thread, bytes, align, [&](heap_type& heap) { return heap.allocate(bytes, align); });
  }
  template <std::size_t Size, std::size_t Align>
  void allocate_fixed(std::size_t thread) {
    allocate(thread, Size, Align,
             [](heap_type& heap) { return heap.template allocate<Size, Align>(); });
  }

  // How a block is freed: with nothing said, with its size, or with a size in the type.
  enum class form : std::uint8_t { plain, sized };

  void free(std::size_t thread, typename live::iterator which, form how) {
    node* const heap = mine_[thread];
    if (heap == nullptr)
      return free_unowned(which, how);
    const auto [at, one] = remove(which);
    done_.remote += one.owner != nullptr && one.owner != heap;
    if (how == form::plain)
      heap->one.deallocate(at);
    else if (one.bytes == 40 && one.align == alloc::natural)
      heap->one.template deallocate<40>(at);
    else if (one.bytes == 3 * segment_bytes && one.align == alloc::natural)
      heap->one.template deallocate<3 * segment_bytes>(at);
    else
      heap->one.deallocate(at, one.bytes, one.align);
  }
  void free_unowned(typename live::iterator which, form how) {
    if constexpr (concurrent) {
      const auto [at, one] = remove(which);
      ++done_.remote;
      if (how == form::plain)
        heap_type::deallocate_unowned(store_, at);
      else
        heap_type::deallocate_unowned(store_, at, one.bytes, one.align);
    } else {
      free(0, which, how);
    }
  }

  void reallocate(std::size_t thread, typename live::iterator which, std::size_t bytes,
                  std::size_t align) {
    if (bytes < live_limit && live_bytes_ + bytes > live_limit)
      return;
    with_heap(thread, [&](node& heap) {
      const std::size_t refused = provider_.refused;
      const auto [at, old] = *which;
      check_bytes(at, old);
      auto* const now = static_cast<std::byte*>(heap.one.reallocate(at, bytes, align));
      if (now == nullptr) {
        check_bytes(at, old);
        return check_refusal(bytes, align, refused);
      }
      check_moved(now, old, bytes);
      live_bytes_ -= old.usable;
      blocks_.erase(which);
      done_.remote += now != at && old.owner != nullptr && old.owner != &heap;
      add(now, bytes, align, now == at ? old.owner : &heap);
    });
  }

  void thread_exit(std::size_t thread) {
    if constexpr (concurrent)
      if (node* const mine = std::exchange(mine_[thread], nullptr)) {
        mine->one.collect_all();
        abandoned_.push(*mine);
      }
  }
  void adopt(std::size_t thread) {
    if (mine_[thread] == nullptr)
      mine_[thread] = take_node();
  }
  // A heap may go when its blocks are back: those others freed too, once handed over.
  void rebuild(std::size_t thread) {
    node* const mine = mine_[thread];
    if (mine == nullptr || owned_by(*mine) != 0)
      return;
    flush_all();
    mine->one.collect_all();
    std::destroy_at(mine);
    std::construct_at(mine, store_);
  }

  void null_and_impossible(std::size_t thread) {
    with_heap(thread, [&](node& heap) {
      heap.one.deallocate(nullptr);
      heap.one.deallocate(nullptr, 64, alloc::natural);
      must(heap.one.allocate(64, 48) == nullptr, "gheap fuzz: an impossible request served");
      must(heap.one.reallocate(nullptr, SIZE_MAX) == nullptr,
           "gheap fuzz: an impossible request served");
      const std::size_t refused = provider_.refused;
      void* const at = heap.one.reallocate(nullptr, 100);
      if (at == nullptr)
        return check_refusal(100, alloc::natural, refused);
      add(static_cast<std::byte*>(at), 100, alloc::natural, &heap);
    });
  }

  void call(reader& in) {
    const auto what = static_cast<op>(in.byte() % static_cast<unsigned>(op::count));
    const auto thread = [&] { return in.byte() % threads; };
    const auto how = [&] { return in.byte() % 2 == 0 ? form::plain : form::sized; };
    switch (what) {
    case op::allocate: {
      const std::size_t who = thread(), bytes = in.size(), align = in.align();
      return allocate_plain(who, bytes, align);
    }
    case op::allocate_many: {
      const std::size_t who = thread(), bytes = in.size(), count = in.byte();
      for (std::size_t i = 0; i < count; ++i)
        allocate_plain(who, bytes, alloc::natural);
      return;
    }
    case op::allocate_fixed: {
      const std::size_t who = thread();
      switch (in.byte() % 3) {
      case 0:
        return allocate_fixed<40, alloc::natural>(who);
      case 1:
        return allocate_fixed<100, 4096>(who);
      default:
        return allocate_fixed<3 * segment_bytes, alloc::natural>(who);
      }
    }
    case op::collect: {
      const std::size_t who = thread(), segments = in.byte();
      return with_heap(who, [&](node& heap) { collect(heap, segments); });
    }
    case op::collect_all:
      return with_heap(thread(), [](node& heap) { heap.one.collect_all(); });
    case op::give_back:
      return with_heap(thread(), [](node& heap) { heap.one.give_back(); });
    case op::flush:
      return with_heap(thread(), [](node& heap) { heap.one.flush(); });
    case op::thread_exit:
      return thread_exit(thread());
    case op::adopt:
      return adopt(thread());
    case op::rebuild:
      return rebuild(thread());
    case op::purge:
      return (void)store_.purge(in.byte());
    case op::wait:
      gheap_test::test_clock::now += std::uint64_t{in.byte()} * 64;
      return;
    case op::refuse:
      provider_.fail_after = provider_.granted + in.byte();
      return;
    case op::serve:
      provider_.fail_after = SIZE_MAX;
      return;
    case op::settle:
      return settle();
    case op::null:
      return null_and_impossible(thread());
    default:
      break;
    }
    // The rest need a block.
    const std::size_t who = what == op::free_unowned ? 0 : thread();
    const std::uint8_t which = in.byte();
    if (blocks_.empty())
      return;
    switch (what) {
    case op::free:
      return free(who, pick(which), form::plain);
    case op::free_sized:
      return free(who, pick(which), form::sized);
    case op::free_unowned:
      return free_unowned(pick(which), how());
    case op::free_many:
      for (std::size_t left = in.byte(); left > 0 && !blocks_.empty(); --left)
        free(who, pick(which), left % 2 == 0 ? form::plain : form::sized);
      return;
    default: {
      const std::size_t bytes = in.size(), align = in.align();
      return reallocate(who, pick(which), bytes, align);
    }
    }
  }

  // ---- the books

  void check_books() {
    std::size_t segments = 0;
    for (const std::unique_ptr<node>& heap : nodes_) {
      if (const char* const what = heap->one.inconsistency())
        wrong(what);
      const gheap::heap_stats now = heap->one.stats();
      must(now.blocks >= owned_by(*heap), "gheap fuzz: a heap counts fewer blocks than are out");
      segments += now.segments;
    }
    const gheap::store_stats store = store_.stats();
    std::size_t large = 0, large_bytes = 0;
    for (const auto& [at, one] : blocks_)
      if (one.owner == nullptr) {
        ++large;
        large_bytes += one.usable;
      }
    must(store.large_blocks == large && store.large_bytes == large_bytes,
         "gheap fuzz: the store counts other large blocks than are out");
    must(store.segments == segments, "gheap fuzz: a segment no heap has");
    must(store.held + store.overhead == provider_.held(),
         "gheap fuzz: the store holds other than what the provider gave");
    must(store.held >= store.cached + large_bytes + segments * segment_bytes,
         "gheap fuzz: the store's parts are more than the whole");
    must(store.returned <= segments * segment_bytes,
         "gheap fuzz: more returned than segments hold");
  }
  // As an idle owner: every other call goes on while the answer is `now`, which has to end, and
  // then nothing another heap freed is left untaken.
  void collect(node& heap, std::size_t segments) {
    if (segments % 2 == 0)
      return (void)heap.one.collect(segments);
    segments = 1; // a call never looks at all of a larger heap
    flush_all();
    // Each page and cached run is found at most twice, and a find starts a round again.
    const std::size_t all = heap.one.stats().segments + 1;
    for (int round = 0; round < 2; ++round) // one may have begun before the flush
      for (std::size_t calls = 0; heap.one.collect(segments) == gheap::more::now; ++calls)
        must(calls < 100 + 70 * all * all, "gheap fuzz: collect says now for ever");
    must(heap.one.stats().blocks == owned_by(heap), "gheap fuzz: collect stopped too early");
  }
  void flush_all() {
    for (const std::unique_ptr<node>& heap : nodes_)
      heap->one.flush();
  }
  // Every free is finished: each heap counts exactly the blocks that are out.
  void settle() {
    flush_all();
    for (const std::unique_ptr<node>& heap : nodes_) {
      heap->one.collect_all();
      must(heap->one.stats().blocks == owned_by(*heap),
           "gheap fuzz: a heap counts other blocks than are out");
    }
  }
  // Everything freed, by whichever thread's turn it is, must be back with the provider.
  void finish() {
    for (std::size_t turn = 0; !blocks_.empty(); ++turn)
      free(turn % threads, blocks_.begin(), turn % 2 == 0 ? form::plain : form::sized);
    settle();
    check_books();
    const gheap::store_stats store = store_.stats();
    must(store.segments == 0 && store.large_blocks == 0 && store.returned == 0,
         "gheap fuzz: memory still in use with every block back");
    gheap_test::test_clock::now += 1u << 20;
    while (store_.purge(4) == gheap::more::now) {
    }
    must(store_.stats().held == 0, "gheap fuzz: memory still held after a purge");
  }

  recording_provider provider_; // after the store has gone, panics if a run is out
  store_type store_;
  gheap::abandoned_list<typename Policy::sync, node> abandoned_;
  std::vector<std::unique_ptr<node>> nodes_;
  node* mine_[threads] = {}; // each thread's heap; none after its exit
  live blocks_;
  std::size_t live_bytes_ = 0;
  std::uint8_t stamp_ = 0;
  summary done_;
};

// Runs one input. `refuse_one`: the provider's request, counted from 0, that is refused.
inline summary run(std::span<const std::uint8_t> input, std::size_t refuse_one = SIZE_MAX) {
  using namespace gheap;
  reader in(input);
  const std::uint8_t policy = in.byte(), options = in.byte();
  const auto as = [&]<class Sync, class Hardening>() {
    // The small shape has the clock, so its cache keeps things; both are tried without delay.
    if ((policy & 4) != 0)
      return differential<heap_policy<Sync, Hardening, small_shape, gheap_test::test_clock>>(
                 options, refuse_one)
          .run(in);
    return differential<heap_policy<Sync, Hardening, huge_page_shape>>(options, refuse_one).run(in);
  };
  switch (policy & 3) {
  case 0:
    return as.template operator()<alloc::concurrent, hardened>();
  case 1:
    return as.template operator()<alloc::concurrent, no_hardening>();
  case 2:
    return as.template operator()<alloc::local, hardened>();
  default:
    return as.template operator()<alloc::local, no_hardening>();
  }
}

} // namespace gheap_fuzz
