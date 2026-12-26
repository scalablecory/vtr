// The table that a callback's number leads to (callback.hpp): rows of places, each twice as
// long as the one before, so that a place never moves and the table has no size to choose.
// One table for each thread, in an image for each core.
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/callback.hpp>

namespace vtr::detail {

namespace {

struct place {
  void* wait = nullptr;   // whose it is; null while it is free
  std::uint32_t turn = 0; // how often it was used: a number with another one is an old one
  std::uint32_t next = 0; // while it is free: the next free place + 1, or 0
};
constexpr std::uint32_t first_row = 32;
constexpr std::uint32_t rows = 27; // 32 * (2^27 - 1) places

constexpr std::uint32_t row_of(std::uint32_t n) noexcept {
  return static_cast<std::uint32_t>(std::bit_width(n / first_row + 1)) - 1;
}
constexpr std::size_t row_bytes(std::uint32_t r) noexcept {
  return (std::size_t{first_row} << r) * sizeof(place);
}

struct table {
  place first[first_row] = {}; // row 0, here, so that a program with few waits allocates nothing
  place* row[rows] = {};       // the others, from the default pool; row[0] stays null
  std::uint32_t used = 0;      // places ever given out
  std::uint32_t free = 0;      // the last one given back + 1; 0: none

  place& at(std::uint32_t n) noexcept {
    if (n < first_row) [[likely]]
      return first[n];
    const std::uint32_t r = row_of(n);
    return row[r][n - first_row * ((1u << r) - 1)];
  }
};

void* first_wait(table& t, std::uint32_t& from) noexcept {
  while (from < t.used)
    if (void* const wait = t.at(from++).wait)
      return wait;
  return nullptr;
}

#if __STDC_HOSTED__
struct thread_table : table {
  constexpr thread_table() noexcept = default;
  thread_table(const thread_table&) = delete;
  thread_table& operator=(const thread_table&) = delete;
  // A call that comes later still, from another thread_local's destructor, finds nothing.
  // While somebody waits all stays as it is: an object with static lifetime, which goes
  // later, may own the coroutine, and gives its wait up then.
  ~thread_table() {
    std::uint32_t from = 0;
    if (first_wait(*this, from))
      return;
    used = free = 0;
    for (std::uint32_t r = 1; r < rows; ++r)
      if (place* const p = std::exchange(row[r], nullptr))
        alloc::default_pool::deallocate(p, row_bytes(r));
  }
};
table& waits() noexcept {
  constinit static thread_local thread_table mine;
  return mine;
}
#else
table& waits() noexcept {
  constinit static table of_core[VTR_ALLOC_MAX_CPUS];
#if VTR_ALLOC_MAX_CPUS == 1
  return of_core[0];
#else
  const unsigned core = vtr_cpu_index();
  VTR_ASSERT(core < VTR_ALLOC_MAX_CPUS);
  return of_core[core];
#endif
}
#endif

} // namespace

wait_number list_wait(void* wait) {
  table& t = waits();
  std::uint32_t n = t.free;
  if (n != 0) {
    t.free = t.at(--n).next;
  } else {
    n = t.used;
    const std::uint32_t r = row_of(n);
    if (r >= rows)
      raise<out_of_space>(errc::no_space);
    if (r != 0 && !t.row[r]) {
      void* const room = alloc::default_pool::allocate(row_bytes(r));
      if (!room)
        raise<out_of_space>(errc::no_space);
      t.row[r] = static_cast<place*>(room);
      for (std::size_t i = 0; i < std::size_t{first_row} << r; ++i)
        ::new (static_cast<void*>(t.row[r] + i)) place;
    }
    ++t.used;
  }
  place& p = t.at(n);
  p.wait = wait;
  return {n, ++p.turn};
}

void* take_wait(wait_number number) noexcept {
  table& t = waits();
  if (number.turn == 0 || number.place >= t.used)
    return nullptr;
  place& p = t.at(number.place);
  if (p.turn != number.turn || !p.wait)
    return nullptr;
  void* const wait = std::exchange(p.wait, nullptr);
  // A place whose turns are used up is not given out again, so no number comes twice.
  if (p.turn != std::numeric_limits<std::uint32_t>::max()) {
    p.next = t.free;
    t.free = number.place + 1;
  }
  return wait;
}

void* next_wait(std::uint32_t& place) noexcept { return first_wait(waits(), place); }

constinit std::atomic<void (*)(callback_front&) noexcept> resume_by{&resume_waiter};

} // namespace vtr::detail
