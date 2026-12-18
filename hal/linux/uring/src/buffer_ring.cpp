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
  entries_ = new (std::nothrow) entry[cfg.entries];
  if (entries_ == nullptr) {
    unwind();
    io::raise_failure(io::error::no_buffer_space);
  }
  for (; taken_from_pool_ < cfg.entries; ++taken_from_pool_) {
    vtr::lease buffer = source.try_acquire();
    if (buffer.empty()) {
      unwind();
      io::raise_failure(io::error::no_buffer_space);
    }
    const auto raw = buffer.detach();
    entries_[taken_from_pool_] = {this, raw.storage, raw.release, raw.ctx, raw.capacity};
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
  for (std::uint32_t id = 0; id < cfg.entries; ++id)
    publish(static_cast<std::uint16_t>(id));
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
  for (std::uint32_t i = 0; i < taken_from_pool_; ++i) {
    const entry& e = entries_[i];
    vtr::lease back(e.storage, e.capacity, e.release, e.ctx); // returns it to the pool
  }
  taken_from_pool_ = 0;
  delete[] entries_;
  entries_ = nullptr;
  if (shared_ != nullptr)
    ::munmap(shared_, shared_size_);
  shared_ = nullptr;
}

void buffer_ring::publish(std::uint16_t id) noexcept {
  const entry& e = entries_[id];
  ::io_uring_buf& slot = shared_->bufs[tail_ & (cfg_.entries - 1)];
  slot.addr = reinterpret_cast<std::uint64_t>(e.storage + cfg_.headroom);
  slot.len = e.capacity - cfg_.headroom;
  slot.bid = id;
  ++tail_;
  // The kernel reads the entry once it sees the tail: release orders the entry before it.
  std::atomic_ref<std::uint16_t>(shared_->tail).store(tail_, std::memory_order_release);
}

vtr::lease buffer_ring::take(std::uint16_t id, std::uint32_t size) noexcept {
  VTR_ASSERT(id < cfg_.entries);
  entry& e = entries_[id];
  ++stats_.taken;
  ++stats_.out;
  vtr::lease buffer(e.storage, e.capacity, &recycle, &e);
  buffer.clear(cfg_.headroom);
  buffer.commit(size);
  return buffer;
}

void buffer_ring::recycle(void* ctx, std::byte*) noexcept {
  auto* e = static_cast<entry*>(ctx);
  buffer_ring& self = *e->owner;
  --self.stats_.out;
  ++self.stats_.recycled;
  self.publish(static_cast<std::uint16_t>(e - self.entries_));
  if (buffer_waiter* w = self.waiters_.pop_front())
    w->retry(w);
}

bool buffer_ring::wait_for_buffer(buffer_waiter& waiter, std::uint64_t seen) noexcept {
  if (stats_.recycled != seen)
    return false; // one came back after the kernel found the ring empty: retry now
  ++stats_.waits;
  if (!waiter.linked())
    waiters_.push_back(waiter);
  return true;
}

} // namespace vtr::uring
