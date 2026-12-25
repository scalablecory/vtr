// The newest of the values that one thread writes and another reads, neither of which ever
// waits for the other (decision 0254 item 12).
//
// There are three slots: one is the writer's, one the reader's, and the third lies between
// them. Each side swaps its own for the one between, with one atomic exchange. So the reader
// has a whole value for as long as it likes, and values that it did not come for are lost.
#pragma once
#include <array>
#include <atomic>
#include <utility>

namespace vtr::audio_effect::detail {
template <class T>
class newest {
public:
  explicit newest(const T& first) : slots_{first, first, first} {}

  // The writer; several take turns by a lock of their own. Throws what assigning a `T`
  // throws, and the reader then never sees `value`.
  void put(T value) {
    slots_[back_] = std::move(value);
    back_ = between_.exchange(back_ | fresh, std::memory_order_acq_rel) & place;
  }
  // The reader: the newest value, which stays as it is until the next call, or null when
  // none has come since the last one.
  const T* take() noexcept {
    if ((between_.load(std::memory_order_relaxed) & fresh) == 0)
      return nullptr;
    front_ = between_.exchange(front_, std::memory_order_acq_rel) & place;
    return &slots_[front_];
  }

private:
  static constexpr unsigned place = 3, fresh = 4;
  std::array<T, 3> slots_;
  unsigned back_ = 0;                // the writer's slot
  unsigned front_ = 1;               // the reader's
  std::atomic<unsigned> between_{2}; // the third, with `fresh` if the reader has not seen it
};
} // namespace vtr::audio_effect::detail
