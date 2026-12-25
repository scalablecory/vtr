#include "native.hpp"

#include <algorithm>
#include <memory>
#include <new>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/rio/registered_pool.hpp>

namespace vtr::rio {

const char* describe(resource what) noexcept {
  switch (what) {
  case resource::none:
    return "nothing";
  case resource::connections:
    return "the limit of connections";
  case resource::locked_bytes:
    return "the limit of registered memory";
  case resource::memory:
    return "the system's memory";
  case resource::registration:
    return "memory Windows would register";
  case resource::completion_queue:
    return "room Windows would give the completion queue";
  case resource::request_queue:
    return "memory Windows would give a socket's request queue";
  }
  return "an unknown resource";
}

// --- registered memory --------------------------------------------------------------------

registered_memory registered_memory::lock(memory_account& account, std::size_t bytes,
                                          refusal& why) noexcept {
  registered_memory made;
  if (!account.allows(bytes)) {
    why = {resource::locked_bytes, 0};
    return made;
  }
  if (bytes > largest_registration) {
    why = {resource::registration, WSAENOBUFS};
    return made;
  }
  void* pages = alloc::pages::allocate(bytes);
  if (pages == nullptr) {
    why = {resource::memory, 0};
    return made;
  }
  RIO_BUFFERID id =
      functions().RIORegisterBuffer(static_cast<char*>(pages), static_cast<DWORD>(bytes));
  if (id == RIO_INVALID_BUFFERID) {
    why = {resource::registration, static_cast<std::uint32_t>(::WSAGetLastError())};
    alloc::pages::deallocate(pages, bytes);
    return made;
  }
  made.base_ = static_cast<std::byte*>(pages);
  made.size_ = bytes;
  made.id_ = id;
  made.account_ = &account;
  account.used += bytes;
  return made;
}

registered_memory::registered_memory(registered_memory&& other) noexcept
    : base_(std::exchange(other.base_, nullptr)), size_(std::exchange(other.size_, 0)),
      id_(other.id_), account_(other.account_) {}

registered_memory& registered_memory::operator=(registered_memory&& other) noexcept {
  // What this had goes with `other`.
  std::swap(base_, other.base_);
  std::swap(size_, other.size_);
  std::swap(id_, other.id_);
  std::swap(account_, other.account_);
  return *this;
}

registered_memory::~registered_memory() {
  if (base_ == nullptr)
    return;
  functions().RIODeregisterBuffer(static_cast<RIO_BUFFERID>(id_));
  alloc::pages::deallocate(base_, size_);
  account_->used -= size_;
}

// --- the pool -----------------------------------------------------------------------------

struct registered_pool::region {
  registered_pool* pool;
  registered_memory memory;
  std::unique_ptr<std::uint8_t[]> states; // a byte for each buffer
  [[nodiscard]] std::uintptr_t start() const noexcept {
    return reinterpret_cast<std::uintptr_t>(memory.bytes().data());
  }
};

registered_pool::~registered_pool() {
  VTR_ASSERT(stats_.live_bytes == 0);
  for (const region* each : regions_)
    delete each;
}

const registered_memory*
registered_pool::region_of(std::span<const std::byte> part) const noexcept {
  const auto after = std::ranges::upper_bound(
      regions_, reinterpret_cast<std::uintptr_t>(part.data()), {}, &region::start);
  if (after == regions_.begin())
    return nullptr;
  const registered_memory& memory = (*std::prev(after))->memory;
  return memory.contains(part) ? &memory : nullptr;
}

// Registers a region of `count` buffers and puts them on the free list.
bool registered_pool::add(std::size_t count) noexcept {
  try {
    auto made = std::make_unique<region>();
    made->pool = this;
    made->states = std::make_unique<std::uint8_t[]>(count);
    regions_.reserve(regions_.size() + 1);
    made->memory = registered_memory::lock(account_, count * stride_, why_);
    if (made->memory.empty())
      return false;
    std::byte* first = made->memory.bytes().data();
    for (std::size_t i = count; i-- > 0;) {
      made->states[i] = free_state;
      push(first + i * stride_, &made->states[i], made.get());
    }
    const auto place = std::ranges::upper_bound(regions_, made->start(), {}, &region::start);
    regions_.insert(place, made.release()); // reserved above: it cannot throw
  } catch (const std::bad_alloc&) {
    why_ = {resource::memory, 0};
    return false;
  }
  count_ += static_cast<std::uint32_t>(count);
  stats_.reserved_bytes += count * size_;
  stats_.cached_bytes += count * size_;
  return true;
}

bool registered_pool::grow(buffer_pool& base) noexcept {
  auto& self = static_cast<registered_pool&>(base);
  const std::size_t has = std::size_t{self.count_} * self.stride_;
  const std::size_t bytes = std::clamp(has, first_region, largest_region);
  std::size_t count = std::max<std::size_t>(bytes / self.stride_, 1);
  const refusal before = self.why_;
  while (!self.add(count)) {
    if (count == 1)
      return false;
    count /= 2;
  }
  self.why_ = before; // a refused larger region is no refusal of this buffer
  return true;
}

void registered_pool::give_back(void* context, std::byte* storage) noexcept {
  auto& home = *static_cast<region*>(context);
  registered_pool& self = *home.pool;
  const auto offset = static_cast<std::size_t>(storage - home.memory.bytes().data());
  VTR_ASSERT(offset < home.memory.bytes().size() && offset % self.stride_ == 0);
  std::uint8_t& state = home.states[offset / self.stride_];
  if (state != leased_state)
    vtr::panic("registered_pool: release of a buffer that is not leased");
  state = free_state;
  self.stats_.live_bytes -= self.size_;
  self.stats_.cached_bytes += self.size_;
  vtr::fill_returned(storage, self.size_);
  self.push(storage, &state, &home);
}

} // namespace vtr::rio
