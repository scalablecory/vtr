// Memory registered with Windows' Registered I/O (decision 0213), and a buffer pool over it
// that grows.
//
// Windows keeps registered memory in RAM. It is registered by the region, off the path of a
// packet: a pool that finds no buffer free registers as much again as it has, from
// first_region up to largest_region at a time, and keeps what it has until it is
// destroyed. So it grows to its peak use, and a burst that comes again finds its buffers.
//
// Growth ends where Windows or the system refuses, or at memory_account::limit if one is
// set. Before that answer a smaller region is tried, down to one buffer. The pool then has
// no lease to give (buffer_pool::try_acquire), and a `refusal` says what ran out.
//
// Ownership: the account outlives the memory counted on it. Windows must have finished with
// a region before it is destroyed. One thread uses all of them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::rio {

// What an engine had no more of.
enum class resource : std::uint8_t {
  none,             // nothing was refused yet
  connections,      // engine_options::connections, all of them open
  locked_bytes,     // engine_options::locked_bytes
  memory,           // the system's pages
  registration,     // RIORegisterBuffer
  completion_queue, // RIOResizeCompletionQueue
  request_queue,    // RIOCreateRequestQueue
};
[[nodiscard]] const char* describe(resource what) noexcept;

// Why something was refused, for a log line.
struct refusal {
  resource what = resource::none;
  std::uint32_t windows_error = 0; // WSAGetLastError(); 0 for a limit and for memory
};

// The registered bytes that one engine and its UDP sockets have together.
struct memory_account {
  std::size_t limit = 0; // 0 for none
  std::size_t used = 0;  // changed by registered_memory
  [[nodiscard]] bool allows(std::size_t bytes) const noexcept {
    return limit == 0 || (used <= limit && bytes <= limit - used);
  }
};

// Pages registered with Windows until this is destroyed.
class registered_memory {
public:
  registered_memory() noexcept = default;
  // `bytes` of them, page-aligned and counted on `account`; empty when refused, with the
  // reason in `why`. At most largest_registration.
  static registered_memory lock(memory_account& account, std::size_t bytes, refusal& why) noexcept;
  registered_memory(registered_memory&& other) noexcept;
  registered_memory& operator=(registered_memory&& other) noexcept;
  ~registered_memory();
  [[nodiscard]] std::span<std::byte> bytes() const noexcept { return {base_, size_}; }
  [[nodiscard]] void* id() const noexcept { return id_; } // the RIO_BUFFERID
  [[nodiscard]] bool empty() const noexcept { return base_ == nullptr; }
  [[nodiscard]] bool contains(std::span<const std::byte> part) const noexcept {
    const auto at = reinterpret_cast<std::uintptr_t>(part.data());
    const auto from = reinterpret_cast<std::uintptr_t>(base_);
    return at >= from && at - from <= size_ && part.size() <= size_ - (at - from);
  }

private:
  std::byte* base_ = nullptr;
  std::size_t size_ = 0;
  void* id_ = nullptr;
  memory_account* account_ = nullptr;
};
// A registration's size is 32 bits wide.
inline constexpr std::size_t largest_registration = 0xffff'ffff;

// The growing pool (the header comment). Its first buffer registers its first region.
class registered_pool : public vtr::buffer_pool {
public:
  static constexpr std::size_t first_region = std::size_t{64} << 10;
  // A region is registered on the loop's thread, which serves nobody meanwhile, so growth
  // stops doubling here. Not less: half of it would still take a whole chunk of the page
  // heap, and commit twice what it holds. The README has the times.
  static constexpr std::size_t largest_region = std::size_t{2} << 20;

  // Buffers of `buffer_size` bytes, above 0. A refusal goes to `why`. Both references
  // outlive the pool.
  registered_pool(std::uint32_t buffer_size, memory_account& account, refusal& why) noexcept
      : buffer_pool(buffer_size, &grow, &give_back), account_(account), why_(why) {}
  // Panics while a buffer is leased.
  ~registered_pool();

  // The region that holds all of `part`, null when none does.
  [[nodiscard]] const registered_memory* region_of(std::span<const std::byte> part) const noexcept;
  [[nodiscard]] std::size_t regions() const noexcept { return regions_.size(); }

private:
  struct region; // one registration (src/registered_pool.cpp)
  static bool grow(buffer_pool& base) noexcept;
  static void give_back(void* context, std::byte* storage) noexcept;
  bool add(std::size_t count) noexcept;

  memory_account& account_;
  refusal& why_;
  std::vector<region*> regions_; // owned, by address
};

} // namespace vtr::rio
