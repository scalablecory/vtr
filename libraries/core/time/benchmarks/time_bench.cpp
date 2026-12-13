// timer_heap against the two structures decision 0092 weighed: the bounded binary heap it
// replaced (copied here as it was) and a hierarchical timing wheel (64 slots a level,
// 1.024 us ticks, cascading, as tokio's). Both exist only in this file, as references.
#include <bit>
#include <cstdint>
#include <memory>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/time/timer_heap.hpp>

namespace {
using vtr::time::instant;

// --- the binary heap timer_heap replaced (bounded, an index in the node) ------------------
struct bin_node {
  instant when{};
  std::uint32_t heap_index = npos;
  static constexpr std::uint32_t npos = 0xffffffffu;
  [[nodiscard]] bool armed() const noexcept { return heap_index != npos; }
};

class binary_heap {
public:
  explicit binary_heap(std::size_t capacity) : slots_(capacity) {}
  bool insert(bin_node& n) noexcept {
    if (size_ == slots_.size())
      return false;
    std::size_t i = size_++;
    place(n, i);
    sift_up(i);
    return true;
  }
  void erase(bin_node& n) noexcept {
    std::size_t i = n.heap_index;
    n.heap_index = bin_node::npos;
    --size_;
    if (i == size_)
      return;
    place(*slots_[size_], i);
    sift_down(i);
    sift_up(i);
  }
  [[nodiscard]] instant next() const noexcept { return size_ ? slots_[0]->when : instant::max(); }
  bin_node* pop_expired(instant now) noexcept {
    if (!size_ || slots_[0]->when > now)
      return nullptr;
    bin_node* n = slots_[0];
    erase(*n);
    return n;
  }

private:
  void place(bin_node& n, std::size_t i) noexcept {
    slots_[i] = &n;
    n.heap_index = static_cast<std::uint32_t>(i);
  }
  void sift_up(std::size_t i) noexcept {
    while (i > 0) {
      std::size_t p = (i - 1) / 2;
      if (!(slots_[i]->when < slots_[p]->when))
        break;
      swap(i, p);
      i = p;
    }
  }
  void sift_down(std::size_t i) noexcept {
    for (;;) {
      std::size_t l = 2 * i + 1, r = l + 1, m = i;
      if (l < size_ && slots_[l]->when < slots_[m]->when)
        m = l;
      if (r < size_ && slots_[r]->when < slots_[m]->when)
        m = r;
      if (m == i)
        return;
      swap(i, m);
      i = m;
    }
  }
  void swap(std::size_t a, std::size_t b) noexcept {
    bin_node* t = slots_[a];
    place(*slots_[b], a);
    place(*t, b);
  }
  std::vector<bin_node*> slots_;
  std::size_t size_ = 0;
};

// --- a hierarchical timing wheel ----------------------------------------------------------
// Deadlines round up to a 1.024 us tick, so a timer fires up to a tick late, and next()
// is the start of the next occupied slot (earlier than the earliest deadline above level
// 0, so a blocked loop wakes early to cascade). 9 levels of 64 slots cover 2^64 ns.
struct wheel_node {
  instant when{};
  wheel_node* next_ = nullptr;
  wheel_node* prev_ = nullptr;
  std::uint16_t slot = npos; // level * 64 + slot, due_slot when expired, npos when unarmed
  static constexpr std::uint16_t npos = 0xffff;
  static constexpr std::uint16_t due_slot = 0xfffe;
  [[nodiscard]] bool armed() const noexcept { return slot != npos; }
};

class timing_wheel {
public:
  static constexpr int shift = 10, bits = 6, slots = 64, levels = 9;

  void insert(wheel_node& n) noexcept {
    const std::uint64_t t = ticks_up(n.when);
    if (t <= elapsed_) {
      push(n, wheel_node::due_slot);
      return;
    }
    const int lvl = level_for(t);
    const auto s = static_cast<int>((t >> (lvl * bits)) & (slots - 1));
    push(n, static_cast<std::uint16_t>(lvl * slots + s));
  }
  void erase(wheel_node& n) noexcept {
    wheel_node*& head = head_of(n.slot);
    if (n.prev_)
      n.prev_->next_ = n.next_;
    else
      head = n.next_;
    if (n.next_)
      n.next_->prev_ = n.prev_;
    if (!head && n.slot != wheel_node::due_slot)
      occ_[n.slot / slots] &= ~(std::uint64_t{1} << (n.slot % slots));
    n.slot = wheel_node::npos;
    n.next_ = n.prev_ = nullptr;
  }
  [[nodiscard]] instant next() const noexcept {
    if (due_)
      return instant{};
    int lvl = 0;
    const std::uint64_t d = next_expiration(lvl);
    return d == ~std::uint64_t{0} ? instant::max()
                                  : instant{static_cast<std::int64_t>(d << shift)};
  }
  wheel_node* pop_expired(instant now) noexcept {
    if (!due_)
      advance(now.ns < 0 ? 0 : static_cast<std::uint64_t>(now.ns) >> shift);
    if (!due_)
      return nullptr;
    wheel_node* n = due_;
    erase(*n);
    return n;
  }

private:
  static std::uint64_t ticks_up(instant w) noexcept {
    if (w.ns <= 0)
      return 0;
    return (static_cast<std::uint64_t>(w.ns) + (1u << shift) - 1) >> shift;
  }
  [[nodiscard]] int level_for(std::uint64_t t) const noexcept {
    const std::uint64_t masked = (elapsed_ ^ t) | (slots - 1);
    const int lvl = (63 - std::countl_zero(masked)) / bits;
    return lvl < levels ? lvl : levels - 1;
  }
  wheel_node*& head_of(std::uint16_t slot) noexcept {
    return slot == wheel_node::due_slot ? due_ : head_[slot / slots][slot % slots];
  }
  void push(wheel_node& n, std::uint16_t slot) noexcept {
    wheel_node*& head = head_of(slot);
    n.slot = slot;
    n.prev_ = nullptr;
    n.next_ = head;
    if (head)
      head->prev_ = &n;
    head = &n;
    if (slot != wheel_node::due_slot)
      occ_[slot / slots] |= std::uint64_t{1} << (slot % slots);
  }
  // The tick at which the next occupied slot starts, the lowest level first; its level.
  [[nodiscard]] std::uint64_t next_expiration(int& level) const noexcept {
    for (int lvl = 0; lvl < levels; ++lvl) {
      const std::uint64_t occ = occ_[lvl];
      if (!occ)
        continue;
      const std::uint64_t slot_range = std::uint64_t{1} << (lvl * bits);
      const std::uint64_t level_range = slot_range << bits;
      const auto now_slot = static_cast<int>((elapsed_ >> (lvl * bits)) & (slots - 1));
      const int slot = (std::countr_zero(std::rotr(occ, now_slot)) + now_slot) % slots;
      const std::uint64_t level_start =
          lvl * bits + bits >= 64 ? 0 : elapsed_ & ~(level_range - 1);
      std::uint64_t deadline = level_start + static_cast<std::uint64_t>(slot) * slot_range;
      if (deadline <= elapsed_ && lvl > 0)
        deadline += level_range;
      level = lvl;
      return deadline;
    }
    return ~std::uint64_t{0};
  }
  void advance(std::uint64_t target) noexcept {
    for (;;) {
      int lvl = 0;
      const std::uint64_t d = next_expiration(lvl);
      if (d > target) {
        if (target > elapsed_)
          elapsed_ = target;
        return;
      }
      elapsed_ = d > elapsed_ ? d : elapsed_;
      const auto s = static_cast<std::uint16_t>(
          lvl * slots + static_cast<int>((d >> (lvl * bits)) & (slots - 1)));
      wheel_node* list = head_of(s);
      head_of(s) = nullptr;
      occ_[lvl] &= ~(std::uint64_t{1} << (s % slots));
      while (list) {
        wheel_node* nx = list->next_;
        if (lvl == 0)
          push(*list, wheel_node::due_slot);
        else
          insert(*list); // cascade to a lower level (or due)
        list = nx;
      }
    }
  }
  std::uint64_t elapsed_ = 0;
  std::uint64_t occ_[levels]{};
  wheel_node* head_[levels][slots]{};
  wheel_node* due_ = nullptr;
};

// --- the workloads ------------------------------------------------------------------------
struct rng {
  std::uint64_t x = 88172645463325252ull;
  std::uint64_t operator()() noexcept {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return x;
  }
};

// The original benchmark: re-arm a random node with a random deadline, pop at the end.
template <class Heap, class Node>
void insert_pop(std::uint64_t n, Heap& h, std::vector<Node>& nodes) {
  rng r;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto& node = nodes[i % nodes.size()];
    if (node.armed())
      h.erase(node);
    node.when = instant{static_cast<std::int64_t>(r() % 100000)};
    (void)h.insert(node);
  }
  while (h.pop_expired(instant::max())) {
  }
}

// Timeouts that are mostly cancelled: `live` operations each hold a timer, all armed
// before the first step. Every step the clock moves 10 us, the loop fires what is due and
// asks for the next deadline (as the executor's loop does), and one operation completes:
// its timer is erased if still armed and armed again for its next operation. 90% of
// deadlines are 10 to 60 s (cancelled long before they fire), 10% are 10 us to 1 ms (most
// fire). `on_fire(node, now)` sees each node popped. Returns how many fired.
inline std::int64_t timeout_after(std::uint64_t x) noexcept {
  return x % 10 == 0 ? 10'000 + static_cast<std::int64_t>(x % 990'000)
                     : 10'000'000'000 + static_cast<std::int64_t>(x % 50'000'000'000);
}
template <class Heap, class Node, class OnFire>
std::uint64_t timeouts(std::uint64_t n, Heap& h, std::vector<Node>& nodes, OnFire on_fire) {
  rng r;
  std::int64_t now = 0;
  std::uint64_t fired = 0;
  for (auto& node : nodes) {
    node.when = instant{timeout_after(r())};
    (void)h.insert(node);
  }
  for (std::uint64_t i = 0; i < n; ++i) {
    now += 10'000;
    while (Node* f = h.pop_expired(instant{now})) {
      on_fire(*f, now);
      ++fired;
    }
    vtr::bench::do_not_optimize(h.next());
    auto& node = nodes[r() % nodes.size()];
    if (node.armed())
      h.erase(node);
    node.when = instant{now + timeout_after(r())};
    (void)h.insert(node);
  }
  for (auto& node : nodes)
    if (node.armed())
      h.erase(node);
  return fired;
}
template <class Heap, class Node>
void timeouts(std::uint64_t n, Heap& h, std::vector<Node>& nodes) {
  vtr::bench::do_not_optimize(timeouts(n, h, nodes, [](Node&, std::int64_t) noexcept {}));
}

template <std::size_t Live>
void pairing_insert_pop(std::uint64_t n) {
  vtr::time::timer_heap h;
  std::vector<vtr::time::timer_node> nodes(Live);
  insert_pop(n, h, nodes);
}
template <std::size_t Live>
void binary_insert_pop(std::uint64_t n) {
  binary_heap h(Live);
  std::vector<bin_node> nodes(Live);
  insert_pop(n, h, nodes);
}
template <std::size_t Live>
void wheel_insert_pop(std::uint64_t n) {
  auto h = std::make_unique<timing_wheel>(); // 4.6 KiB of slot heads, fresh each run
  std::vector<wheel_node> nodes(Live);
  insert_pop(n, *h, nodes);
}
template <std::size_t Live>
void pairing_timeouts(std::uint64_t n) {
  vtr::time::timer_heap h;
  std::vector<vtr::time::timer_node> nodes(Live);
  timeouts(n, h, nodes);
}
template <std::size_t Live>
void binary_timeouts(std::uint64_t n) {
  binary_heap h(Live);
  std::vector<bin_node> nodes(Live);
  timeouts(n, h, nodes);
}
template <std::size_t Live>
void wheel_timeouts(std::uint64_t n) {
  auto h = std::make_unique<timing_wheel>();
  std::vector<wheel_node> nodes(Live);
  timeouts(n, *h, nodes);
}
} // namespace

BENCHMARK("time: timer heap insert+pop (1024 live)", n) { pairing_insert_pop<1024>(n); }
BENCHMARK("time: binary heap insert+pop (1024 live)", n) { binary_insert_pop<1024>(n); }
BENCHMARK("time: timing wheel insert+pop (1024 live)", n) { wheel_insert_pop<1024>(n); }
BENCHMARK("time: timer heap timeouts, 90% cancelled (16 live)", n) { pairing_timeouts<16>(n); }
BENCHMARK("time: binary heap timeouts, 90% cancelled (16 live)", n) { binary_timeouts<16>(n); }
BENCHMARK("time: timing wheel timeouts, 90% cancelled (16 live)", n) { wheel_timeouts<16>(n); }
BENCHMARK("time: timer heap timeouts, 90% cancelled (1024 live)", n) {
  pairing_timeouts<1024>(n);
}
BENCHMARK("time: binary heap timeouts, 90% cancelled (1024 live)", n) {
  binary_timeouts<1024>(n);
}
BENCHMARK("time: timing wheel timeouts, 90% cancelled (1024 live)", n) {
  wheel_timeouts<1024>(n);
}
BENCHMARK("time: timer heap timeouts, 90% cancelled (65536 live)", n) {
  pairing_timeouts<65536>(n);
}
BENCHMARK("time: binary heap timeouts, 90% cancelled (65536 live)", n) {
  binary_timeouts<65536>(n);
}
BENCHMARK("time: timing wheel timeouts, 90% cancelled (65536 live)", n) {
  wheel_timeouts<65536>(n);
}

VTR_BENCH_MAIN
