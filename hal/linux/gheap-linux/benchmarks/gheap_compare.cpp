// The general heap beside the C library's malloc, mimalloc and tcmalloc: one program, one set
// of flags and one call through a pointer for each (compare_allocators.hpp). One process
// measures one allocator at one workload, so that none inherits another's memory; compare.py
// runs them all in turn and prints the tables.
//
//   gheap_compare --allocator NAME --workload NAME   prints "metric: value unit" lines
//   gheap_compare --list                             the allocators this machine has, the workloads
//   gheap_compare --quick                            each at each, briefly: only that they run
#include "compare_allocators.hpp"
#include "compare_tools.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/bench/bench.hpp>

namespace compare {
namespace {

using vtr::bench::do_not_optimize;

bool quick = false;
// How much of a workload to run.
std::size_t amount(std::size_t measured) {
  return quick ? std::max<std::size_t>(measured / 200, 64) : measured;
}

void report(const std::string& metric, double value, const char* unit) {
  std::printf("%s: %.3f %s\n", metric.c_str(), value, unit);
}

void* must_allocate(const allocator& from, std::size_t bytes) {
  void* const block = from.allocate(bytes);
  if (block == nullptr) {
    std::fprintf(stderr, "gheap_compare: %.*s has no memory\n", static_cast<int>(from.name.size()),
                 from.name.data());
    std::exit(1);
  }
  return block;
}

// 64 blocks of one size out, then back: every block is the thread's own.
void local(const allocator& from) {
  pin(0);
  for (const auto& [bytes, count] : {std::pair<std::size_t, std::size_t>{16, 40'000'000},
                                     {64, 40'000'000},
                                     {256, 40'000'000},
                                     {4096, 10'000'000},
                                     {100 << 10, 1'000'000}}) {
    void* blocks[64];
    const auto rounds = [&](std::size_t n) {
      for (std::size_t i = 0; i < n; i += 64) {
        for (void*& block : blocks) {
          block = from.allocate(bytes);
          do_not_optimize(block);
        }
        for (void* const block : blocks)
          from.deallocate(block);
      }
    };
    rounds(amount(count) / 10);
    const double start = seconds();
    rounds(amount(count));
    report("local " + std::to_string(bytes) + " B",
           (seconds() - start) * 1e9 / static_cast<double>(amount(count)), "ns");
  }
}

// 10,000 blocks live, of Pareto sizes; each step replaces one by chance. A block's ends are
// written, as a program would, so a step has the cache misses of using what it is given.
struct mixed_step {
  std::uint32_t slot, bytes;
};
constexpr std::size_t mixed_live = 10'000, mixed_steps = 1u << 16;

void* use(void* block, std::size_t bytes) noexcept {
  static_cast<volatile std::byte*>(block)[0] = std::byte{1};
  static_cast<volatile std::byte*>(block)[bytes - 1] = std::byte{1};
  return block;
}

struct mixed_state {
  table<mixed_step> steps{mixed_steps};
  table<void*> live{mixed_live};
  explicit mixed_state(const allocator& from) {
    random_source random(1);
    for (mixed_step& step : steps)
      step = {static_cast<std::uint32_t>(random.next() % mixed_live),
              static_cast<std::uint32_t>(pareto_size(random))};
    for (void*& block : live) {
      const std::size_t bytes = pareto_size(random);
      block = use(must_allocate(from, bytes), bytes);
    }
  }
  void clear(const allocator& from) {
    for (void* const block : live)
      from.deallocate(block);
  }
};

void mixed(const allocator& from) {
  pin(0);
  mixed_state state(from);
  const auto run = [&](std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
      const mixed_step step = state.steps[i % mixed_steps];
      from.deallocate(state.live[step.slot]);
      state.live[step.slot] = use(from.allocate(step.bytes), step.bytes);
    }
  };
  const std::size_t count = amount(20'000'000);
  run(count / 10);
  const double start = seconds();
  run(count);
  report("mixed", (seconds() - start) * 1e9 / static_cast<double>(count), "ns");
  state.clear(from);
}

// The same steps, each call timed on its own: what a slow path costs the call that meets it.
void latency(const allocator& from) {
  pin(0);
  mixed_state state(from);
  const std::size_t count = amount(4'000'000);
  table<std::uint32_t> allocations(count), frees(count), nothing(count);
  const auto run = [&](std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
      const mixed_step step = state.steps[i % mixed_steps];
      const std::uint64_t start = ticks();
      from.deallocate(state.live[step.slot]);
      const std::uint64_t freed = ticks();
      void* const block = from.allocate(step.bytes);
      const std::uint64_t done = ticks();
      frees[i] = static_cast<std::uint32_t>(freed - start);
      allocations[i] = static_cast<std::uint32_t>(done - freed);
      nothing[i] = static_cast<std::uint32_t>(ticks() - done);
      state.live[step.slot] = use(block, step.bytes);
    }
  };
  run(count / 4);
  run(count);
  const std::pair<const char*, table<std::uint32_t>*> kinds[] = {
      {"allocate", &allocations}, {"free", &frees}, {"the clock alone", &nothing}};
  const std::pair<const char*, double> parts[] = {
      {"p99", 0.99}, {"p99.9", 0.999}, {"p99.99", 0.9999}};
  for (const auto& [kind, values] : kinds)
    for (const auto& [label, part] : parts)
      report(std::string(kind) + " " + label,
             percentile({values->begin(), values->end()}, part) * ns_per_tick(), "ns");
  state.clear(from);
}

// A ring one thread fills and one empties.
struct alignas(128) ring {
  static constexpr std::size_t places = 1024;
  alignas(128) std::atomic<std::size_t> put{0};
  alignas(128) std::atomic<std::size_t> taken{0};
  alignas(128) void* blocks[places] = {};

  void push(void* block) noexcept {
    const std::size_t at = put.load(std::memory_order_relaxed);
    wait_until([&] { return at - taken.load(std::memory_order_acquire) < places; });
    blocks[at % places] = block;
    put.store(at + 1, std::memory_order_release);
  }
  void* pop() noexcept {
    const std::size_t at = taken.load(std::memory_order_relaxed);
    wait_until([&] { return put.load(std::memory_order_acquire) != at; });
    void* const block = blocks[at % places];
    taken.store(at + 1, std::memory_order_release);
    return block;
  }
};

// One thread allocates; `consumers` others free what they are dealt in turn, so neighbours in
// a page are freed by different threads at the same time. Nothing is freed where it was
// allocated.
void handoff(const allocator& from, std::size_t consumers) {
  const std::size_t each = amount(20'000'000) / consumers;
  table<ring> rings(consumers);
  for (ring& one : rings)
    ::new (static_cast<void*>(&one)) ring;
  const double took = on_threads(consumers + 1, [&, each](std::size_t thread) {
    if (thread == 0) {
      random_source random(1);
      for (std::size_t i = 0; i < each; ++i)
        for (ring& one : rings) {
          const std::size_t bytes = 16 + random.next() % 240;
          one.push(use(must_allocate(from, bytes), bytes));
        }
      return;
    }
    ring& mine = rings[thread - 1];
    for (std::size_t i = 0; i < each; ++i)
      from.deallocate(mine.pop());
  });
  report("handoff to " + std::to_string(consumers),
         took * 1e9 / static_cast<double>(each * consumers), "ns");
}

// Every thread allocates, puts the block where another's was and frees that one: with more
// than a few threads nearly every free is of another's block, and any page's blocks are freed
// by all of them at once.
void exchange(const allocator& from, std::size_t threads) {
  struct alignas(64) place {
    std::atomic<void*> block{nullptr};
  };
  constexpr std::size_t places = 4096;
  table<place> shared(places);
  const std::size_t each = amount(8'000'000);
  const double took = on_threads(threads, [&, each](std::size_t thread) {
    random_source random(thread + 1);
    for (std::size_t i = 0; i < each; ++i) {
      const std::uint64_t bits = random.next();
      const std::size_t bytes = 16 + (bits >> 32) % 240;
      void* const block = use(must_allocate(from, bytes), bytes);
      if (void* const old = shared[bits % places].block.exchange(block, std::memory_order_acq_rel))
        from.deallocate(old);
    }
  });
  report("exchange, threads: " + std::to_string(threads), took * 1e9 / static_cast<double>(each),
         "ns");
  for (place& one : shared)
    if (void* const left = one.block.load())
      from.deallocate(left);
}

// The process's memory above what it was before the first block, as blocks of Pareto sizes come,
// nine of ten go by chance, a program goes on for a while, and the rest goes.
void burst(const allocator& from) {
  pin(0);
  const std::size_t asked_for = amount(std::size_t{1} << 30);
  table<void*> blocks(asked_for / 64);
  const memory_use before = memory_now();
  const auto grown = [&] { return memory_now().resident - before.resident; };
  random_source random(1);
  std::size_t asked = 0, count = 0, left = 0;
  for (; asked < asked_for && count < blocks.size(); ++count) {
    const std::size_t bytes = pareto_size(random);
    blocks[count] = must_allocate(from, bytes);
    std::memset(blocks[count], 1, bytes);
    asked += bytes;
  }
  report("asked for", static_cast<double>(asked) / (1 << 20), "MiB");
  report("at the peak", grown(), "MiB");
  report("huge pages at the peak", memory_now().huge - before.huge, "MiB");
  for (std::size_t i = 0; i < count; ++i)
    if (random.next() % 10 != 0) {
      from.deallocate(blocks[i]);
      blocks[i] = nullptr;
    } else {
      ++left;
    }
  report("a tenth left", grown(), "MiB");
  const auto go_on = [&] { // small work for longer than any delay before memory goes back
    for (int turn = 0; turn < (quick ? 2 : 30); ++turn) {
      ::usleep(50'000);
      void* some[1000];
      for (void*& block : some)
        block = must_allocate(from, 200);
      for (void* const block : some)
        from.deallocate(block);
    }
  };
  go_on();
  report("a tenth left, 1.5 s later", grown(), "MiB");
  from.give_back();
  report("a tenth left, given back", grown(), "MiB");
  for (void* const block : blocks)
    if (block != nullptr)
      from.deallocate(block);
  go_on();
  report("nothing left, 1.5 s later", grown(), "MiB");
  from.give_back();
  report("nothing left, given back", grown(), "MiB");
  do_not_optimize(left);
}

// 2,000 blocks of 1 to 300 kB, of which nine of ten go by chance and are allocated and written
// again, over and over: what giving memory back by itself saves, and what taking it again costs.
// Then all go, in random order.
void swing(const allocator& from) {
  pin(0);
  struct place {
    void* block;
  };
  table<place> places(quick ? 64 : 2000);
  random_source random(1);
  const memory_use before = memory_now();
  const auto grown = [&] { return memory_now().resident - before.resident; };
  const auto fill = [&] {
    for (place& one : places)
      if (one.block == nullptr) {
        const std::size_t bytes = 1000 + random.next() % 300'000;
        one.block = must_allocate(from, bytes);
        std::memset(one.block, 1, bytes);
      }
  };
  const auto thin = [&] {
    for (place& one : places)
      if (one.block != nullptr && random.next() % 10 != 0) {
        from.deallocate(one.block);
        one.block = nullptr;
      }
  };
  fill();
  report("at the peak", grown(), "MiB");
  thin();
  report("a tenth left", grown(), "MiB");
  int done = 0;
  for (const int rounds : {20, 200}) {
    const double start = seconds();
    const int first = done;
    for (; done < (quick ? first + 1 : rounds); ++done) {
      fill();
      thin();
    }
    report("rounds " + std::to_string(first + 1) + " to " + std::to_string(rounds) + ", each",
           (seconds() - start) * 1e6 / (done - first), "us");
  }
  report("a tenth left after them", grown(), "MiB");
  fill();
  for (std::size_t i = places.size(); i > 1; --i)
    std::swap(places[i - 1], places[random.next() % i]);
  const double start = seconds();
  for (const place& one : places)
    from.deallocate(one.block);
  report("all freed", (seconds() - start) * 1e6, "us");
}

// 64 MiB of 64-byte blocks, visited in random order: how well the allocator's memory suits the
// TLB, and whether the blocks lie close.
void walk(const allocator& from) {
  pin(0);
  const std::size_t count = amount(1u << 20);
  table<void**> order(count);
  for (void**& block : order) {
    block = static_cast<void**>(must_allocate(from, 64));
    *block = nullptr;
  }
  random_source random(1);
  for (std::size_t i = count; i > 1; --i)
    std::swap(order[i - 1], order[random.next() % i]);
  for (std::size_t i = 0; i < count; ++i)
    *order[i] = order[(i + 1) % count];
  void** at = order[0];
  const auto run = [&](std::size_t n) {
    for (std::size_t i = 0; i < n; ++i)
      at = static_cast<void**>(*at);
    do_not_optimize(at);
  };
  const tlb_counter walks;
  const std::size_t steps = amount(10'000'000);
  run(count);
  const std::uint64_t walks_before = walks.now();
  const double start = seconds();
  run(steps);
  const double took = seconds() - start;
  const std::uint64_t walked = walks.now() - walks_before;
  report("walk", took * 1e9 / static_cast<double>(steps), "ns");
  if (walks.counts())
    report("dTLB misses a step", static_cast<double>(walked) / static_cast<double>(steps), "");
  report("huge pages", memory_now().huge, "MiB");
  for (void** const block : order)
    from.deallocate(block);
}

// Coroutine frames: eight deep, the last made the first to go, each freed with its size.
void frames(const allocator& from) {
  pin(0);
  constexpr std::size_t deep = 8, stacks = 512;
  table<std::uint32_t> sizes(deep * stacks);
  random_source random(1);
  for (std::uint32_t& size : sizes)
    size = static_cast<std::uint32_t>(96 + random.next() % 1200);
  const auto run = [&](std::size_t n) {
    void* frame[deep];
    for (std::size_t i = 0; i < n; i += deep) {
      const std::uint32_t* const size = &sizes[i % (deep * stacks)];
      for (std::size_t level = 0; level < deep; ++level)
        frame[level] = use(from.allocate(size[level]), 16);
      for (std::size_t level = deep; level-- > 0;)
        from.deallocate_sized(frame[level], size[level]);
    }
  };
  const std::size_t count = amount(40'000'000);
  run(count / 10);
  const double start = seconds();
  run(count);
  report("frames", (seconds() - start) * 1e9 / static_cast<double>(count), "ns");
}

struct workload {
  std::string_view name;
  void (*run)(const allocator& from);
  bool needs_plain_free = true;
};
constexpr workload workloads[] = {
    {"local", local},
    {"mixed", mixed},
    {"latency", latency},
    {"handoff",
     [](const allocator& from) {
       for (std::size_t n : {1u, 4u, 8u})
         handoff(from, n);
     }},
    {"exchange",
     [](const allocator& from) {
       for (std::size_t n : {1u, 2u, 4u, 8u, 16u})
         exchange(from, n);
     }},
    {"burst", burst},
    {"swing", swing},
    {"walk", walk},
    {"frames", frames, false},
};

// Whether the pair makes sense: default_pool cannot free without the size.
bool runs(const workload& what, const allocator& from) {
  return !what.needs_plain_free || from.deallocate != nullptr;
}

int main(int argc, char** argv) {
  std::string_view allocator_name, workload_name;
  bool list = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view flag = argv[i];
    if (flag == "--quick")
      quick = true;
    else if (flag == "--list")
      list = true;
    else if (flag == "--allocator" && i + 1 < argc)
      allocator_name = argv[++i];
    else if (flag == "--workload" && i + 1 < argc)
      workload_name = argv[++i];
    else
      return std::fprintf(stderr, "gheap_compare: unknown argument %s\n", argv[i]), 2;
  }
  if (!quick && !list && (allocator_name.empty() || workload_name.empty()))
    return std::fprintf(stderr, "gheap_compare: --allocator and --workload, --list or --quick\n"),
           2;
  int ran = 0;
  for (const std::string_view name : names) {
    if (!allocator_name.empty() && name != allocator_name)
      continue;
    const std::optional<allocator> from = by_name(name);
    if (!from) {
      std::fprintf(stderr, "gheap_compare: %s is not installed: not measured\n", name.data());
      continue;
    }
    for (const workload& what : workloads) {
      if ((!workload_name.empty() && what.name != workload_name) || !runs(what, *from))
        continue;
      ++ran;
      if (list || quick)
        std::printf("%s %s\n", name.data(), what.name.data());
      if (!list)
        what.run(*from);
    }
  }
  return ran == 0 ? 1 : 0;
}

} // namespace
} // namespace compare

int main(int argc, char** argv) { return compare::main(argc, argv); }
