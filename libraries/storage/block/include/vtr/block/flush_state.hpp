// What a file system knows of its writes that no flush has made safe yet, and what a failed
// flush means for them (decision 0241).
//
// A disk may forget completed writes until a flush succeeds. When one fails, nobody knows
// which it kept, and the next may succeed without them. So a cached sector that was sent stays
// `unflushed` until a flush has succeeded, and after a failure it is dirty again: the next
// sync writes it once more. File data that is not in the cache any more (a run that never was,
// or an evicted sector) cannot be written again: then the writes are lost, for good.
//
// The file system calls, in this order: written() before each write request; left_cache()
// after one whose bytes the cache does not keep; asked() once the flush is on its way;
// succeeded() or failed() with its answer. unanswered() before the next sync turns a flush
// whose answer never came (an exception, a dropped operation) into a failed one.
#pragma once

#include <vtr/block/sector_cache.hpp>

#include <span>

namespace vtr::block {

// What one file system knows of its flushes. A new mount starts with a new one.
class flush_state {
public:
  // `forgets`: the device may lose a completed write that no flush covered
  // (io::block_geometry::volatile_cache). One that may not has nothing to lose in a flush.
  explicit constexpr flush_state(bool forgets = true) noexcept : forgets_(forgets) {}

  // Something was written, or may have been, since the last flush that succeeded.
  [[nodiscard]] bool needed() const noexcept { return needed_; }
  // A flush failed after some of what it covered had left the cache.
  [[nodiscard]] bool lost() const noexcept { return lost_; }

  void written() noexcept { needed_ = true; }
  void left_cache() noexcept { unheld_ = true; }
  void asked() noexcept { asked_ = true; }

  // Out of line, as failed() is: one copy serves the volumes on every device and cache size.
  template <class Kind>
  [[gnu::noinline]] void succeeded(std::span<cached_sector<Kind>> cache) noexcept {
    needed_ = unheld_ = asked_ = false;
    for (cached_sector<Kind>& e : cache) {
      if (!e.dirty)
        e.fresh = false;
      e.unflushed = false;
    }
  }

  // Another user's flush of the same device counts too. Once the writes are lost nothing is
  // written again, so no sector waits for it.
  template <class Kind>
  [[gnu::noinline]] void failed(std::span<cached_sector<Kind>> cache) noexcept {
    asked_ = false;
    lost_ = lost_ || (unheld_ && forgets_);
    for (cached_sector<Kind>& e : cache) {
      e.dirty = e.dirty || (e.unflushed && !lost_);
      e.unflushed = e.unflushed && !lost_;
    }
  }

  template <class Kind>
  void unanswered(std::span<cached_sector<Kind>> cache) noexcept {
    if (asked_)
      failed(cache);
  }

private:
  bool forgets_;
  bool needed_ = false, unheld_ = false, asked_ = false, lost_ = false;
};

} // namespace vtr::block
