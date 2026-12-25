// An image with no memory left: every piece that the default pool will give, down to its
// smallest, is held until this object goes. What the image does meanwhile has to do without.
#pragma once

#include <cstddef>
#include <new>
#include <vtr/allocators/pool.hpp>

class take_all_memory {
public:
  take_all_memory() noexcept {
    for (std::size_t size = std::size_t{64} << 20; size > small; size /= 2)
      take_all_of(size);
    // Every size that has free blocks of its own.
    for (std::size_t size = small; size != 0; size -= 16)
      take_all_of(size);
  }
  take_all_memory(const take_all_memory&) = delete;
  take_all_memory& operator=(const take_all_memory&) = delete;
  ~take_all_memory() {
    while (piece* const p = first_) {
      first_ = p->next;
      vtr::alloc::default_pool::deallocate(p, p->size, 16);
    }
  }

private:
  struct piece {
    piece* next;
    std::size_t size;
  };
  static constexpr std::size_t small = vtr::alloc::buckets::max_bytes;
  static_assert(sizeof(piece) <= 16);

  void take_all_of(std::size_t size) noexcept {
    while (void* const got = vtr::alloc::default_pool::allocate(size, 16))
      first_ = new (got) piece{first_, size};
  }

  piece* first_ = nullptr;
};
