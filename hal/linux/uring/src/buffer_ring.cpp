#include <vtr/uring/buffer_ring.hpp>

#include <atomic>
#include <cerrno>
#include <linux/io_uring.h>
#include <new>
#include <sys/mman.h>
#include <vtr/core/panic.hpp>

namespace vtr::uring {

buffer_ring::buffer_ring(ring& owner, vtr::buffer_pool& source, buffer_ring_config cfg)
    : ring_(&owner), source_(&source), cfg_(cfg) {
  if (!cfg.valid() || source.buffer_size() <= cfg.headroom)
    io::raise_failure(io::error::invalid_argument);
  shared_size_ = cfg.entries * sizeof(::io_uring_buf);
  void* map =
      ::mmap(nullptr, shared_size_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (map == MAP_FAILED)
    io::raise_failure(from_errno(errno));
  shared_ = static_cast<::io_uring_buf_ring*>(map);
  const std::uint32_t chunks = (cfg.entries + chunk_entries - 1) / chunk_entries;
  chunks_ = new (std::nothrow) entry* [chunks] {};
  if (chunks_ == nullptr) {
    unwind();
    io::raise_failure(io::error::no_buffer_space);
  }
  ::io_uring_buf_reg reg{};
  reg.ring_addr = reinterpret_cast<std::uint64_t>(shared_);
  reg.ring_entries = cfg.entries;
  reg.bgid = cfg.group;
  if (const int r = owner.register_resource(IORING_REGISTER_PBUF_RING, &reg, 1); r < 0) {
    unwind();
    if (r == -EEXIST)
      vtr::raise<vtr::state_conflict>(vtr::errc::exists);
    io::raise_failure(r == -EINVAL ? io::error::unsupported : from_errno(-r));
  }
  registered_ = true;
  for (std::uint32_t i = 0; i < cfg.spare; ++i) {
    if (!grow()) {
      unwind();
      io::raise_failure(io::error::no_buffer_space);
    }
  }
}

buffer_ring::~buffer_ring() {
  if (stats_.out != 0)
    vtr::panic("uring::buffer_ring: destroyed while a reader holds one of its buffers");
  VTR_ASSERT(waiters_.empty());
  unwind();
}

void buffer_ring::unwind() noexcept {
  if (registered_) {
    ::io_uring_buf_reg reg{};
    reg.bgid = cfg_.group;
    (void)ring_->register_resource(IORING_UNREGISTER_PBUF_RING, &reg, 1);
    registered_ = false;
  }
  if (chunks_ != nullptr) {
    for (std::uint32_t id = 0; id < minted_; ++id) {
      const entry& e = at(id);
      if (e.storage != nullptr)
        vtr::lease back(e.storage, e.capacity, e.release, e.ctx); // returns it to the pool
    }
    for (std::uint32_t c = 0; c * chunk_entries < minted_; ++c)
      delete[] chunks_[c];
    delete[] chunks_;
    chunks_ = nullptr;
  }
  minted_ = 0;
  stats_.ready = 0;
  if (shared_ != nullptr)
    ::munmap(shared_, shared_size_);
  shared_ = nullptr;
}

bool buffer_ring::grow() noexcept {
  std::uint32_t id = free_ids_;
  if (id == no_id) {
    if (minted_ == cfg_.entries)
      return false; // every slot holds a buffer
    if (minted_ % chunk_entries == 0) {
      entry*& chunk = chunks_[minted_ / chunk_entries];
      chunk = new (std::nothrow) entry[chunk_entries];
      if (chunk == nullptr)
        return false;
    }
    id = minted_++;
    at(id) = {.owner = this, .id = static_cast<std::uint16_t>(id)};
  } else {
    free_ids_ = at(id).next_free;
  }
  entry& e = at(id);
  vtr::lease buffer = source_->try_acquire();
  if (buffer.empty()) { // the id goes back on the free list
    e.next_free = free_ids_;
    free_ids_ = static_cast<std::uint16_t>(id);
    return false;
  }
  const auto raw = buffer.detach();
  e.storage = raw.storage;
  e.release = raw.release;
  e.ctx = raw.ctx;
  e.capacity = raw.capacity;
  ++stats_.acquired;
  publish(static_cast<std::uint16_t>(id));
  return true;
}

void buffer_ring::publish(std::uint16_t id) noexcept {
  const entry& e = at(id);
  ::io_uring_buf& slot = shared_->bufs[tail_ & (cfg_.entries - 1)];
  slot.addr = reinterpret_cast<std::uint64_t>(e.storage + cfg_.headroom);
  slot.len = e.capacity - cfg_.headroom;
  slot.bid = id;
  ++tail_;
  ++stats_.published;
  ++stats_.ready;
  // The kernel reads the entry once it sees the tail: release orders the entry before it.
  std::atomic_ref<std::uint16_t>(shared_->tail).store(tail_, std::memory_order_release);
}

vtr::lease buffer_ring::take(std::uint16_t id, std::uint32_t size) noexcept {
  VTR_ASSERT(id < minted_);
  entry& e = at(id);
  VTR_ASSERT(e.storage != nullptr);
  ++stats_.taken;
  ++stats_.out;
  --stats_.ready;
  vtr::lease buffer(e.storage, e.capacity, &recycle, &e);
  buffer.clear(cfg_.headroom);
  buffer.commit(size);
  if (stats_.ready < cfg_.spare)
    (void)grow(); // the next receive finds one; a dry pool is met at its ENOBUFS
  return buffer;
}

void buffer_ring::recycle(void* ctx, std::byte*) noexcept {
  auto* e = static_cast<entry*>(ctx);
  buffer_ring& self = *e->owner;
  --self.stats_.out;
  if (self.stats_.ready >= 2 * self.cfg_.spare && self.waiters_.empty()) {
    vtr::lease back(e->storage, e->capacity, e->release, e->ctx); // returns it to the pool
    e->storage = nullptr;
    e->next_free = self.free_ids_;
    self.free_ids_ = e->id;
    ++self.stats_.returned;
    return;
  }
  ++self.stats_.recycled;
  self.publish(e->id);
  if (buffer_waiter* w = self.waiters_.pop_front())
    w->retry(w);
}

bool buffer_ring::wait_for_buffer(buffer_waiter& waiter, std::uint64_t seen) noexcept {
  if (stats_.published != seen)
    return false; // one came back after the kernel found the ring empty: retry now
  if (grow())
    return false; // the pool gave one
  ++stats_.waits;
  wait_for_release(waiter);
  return true;
}

void buffer_ring::configure_selected_spare(std::uint32_t spare) noexcept {
  VTR_ASSERT(spare <= cfg_.entries);
  cfg_.spare = spare;
}

void buffer_ring::recover_source() noexcept {
  while (stats_.ready < cfg_.spare) {
    if (!grow())
      break;
  }
  // Callbacks may re-register themselves when native slots remain exhausted.
  // Each waiter present at entry is observed at most once per publication.
  const auto waiting = waiters_.size();
  for (std::size_t index = 0; index < waiting; ++index) {
    auto* waiter = waiters_.pop_front();
    if (waiter == nullptr)
      break;
    if (stats_.ready == 0)
      (void)grow();
    waiter->retry(waiter);
  }
}

bool buffer_ring::recover_capacity(bool (*retry)(buffer_ring&, buffer_waiter*) noexcept) noexcept {
  bool progress = false;
  auto remaining = waiters_.size();
  while (remaining-- != 0) {
    if (ring_->table().in_use() == ring_->table().capacity() || !ring_->reserve_sqes(1))
      break;
    auto* waiter = waiters_.pop_front();
    if (waiter == nullptr)
      break;
    progress |= retry(*this, waiter);
  }
  return progress;
}

} // namespace vtr::uring
