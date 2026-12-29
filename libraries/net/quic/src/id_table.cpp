// The endpoint's index of connection IDs (vtr/quic/detail/id_table.hpp).
#include <bit>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/quic/detail/id_table.hpp>

namespace vtr::quic::detail {

bool id_table::insert(std::uint32_t hash, std::uint32_t number) noexcept {
  VTR_ASSERT(number != 0);
  if (entries_ * 2 >= homes_ && !resize(homes_ == 0 ? least_homes : homes_ * 2))
    return false;
  for (;;) {
    bucket* at = buckets_ + home(hash);
    while (at->number != 0 && at->hash <= hash)
      ++at;
    bucket* gap = at;
    while (gap->number != 0)
      ++gap;
    if (gap != buckets_ + room(homes_) - 1) {
      for (; gap != at; --gap)
        *gap = gap[-1];
      *at = {hash, number};
      ++entries_;
      return true;
    }
    // The tail is full. With a good hash that is a matter of luck, and twice the homes end it;
    // with so many equal ones that they do not, the entry is refused.
    if (entries_ * 8 < homes_ || !resize(homes_ * 2))
      return false;
  }
}

void id_table::erase(std::uint32_t hash, std::uint32_t number) noexcept {
  VTR_ASSERT(buckets_ != nullptr);
  std::size_t at = home(hash);
  while (buckets_[at].hash != hash || buckets_[at].number != number) {
    VTR_ASSERT(buckets_[at].number != 0); // it is not here
    ++at;
  }
  for (; buckets_[at + 1].number != 0 && home(buckets_[at + 1].hash) <= at; ++at)
    buckets_[at] = buckets_[at + 1];
  buckets_[at] = {};
  --entries_;
  if (entries_ == 0)
    give_back();
  else if (homes_ > least_homes && entries_ * 8 < homes_)
    (void)resize(homes_ / 2); // without memory it stays large
}

bool id_table::resize(std::size_t homes) noexcept {
  if (homes > (std::size_t{1} << 31))
    return false;
  void* memory = alloc::default_pool{}.allocate(room(homes) * sizeof(bucket), alignof(bucket));
  if (memory == nullptr)
    return false;
  auto* made = static_cast<bucket*>(memory);
  for (std::size_t i = 0; i < room(homes); ++i)
    ::new (static_cast<void*>(made + i)) bucket;
  const auto shift = static_cast<unsigned>(32 - std::countr_zero(homes));
  // Without a branch for the empty buckets, half of all: such a one is written too, and the
  // next writes over it.
  std::size_t next = 0;
  for (std::size_t i = 0; i < (homes_ == 0 ? 0 : room(homes_)); ++i) {
    const bucket b = buckets_[i];
    const std::size_t first = b.hash >> shift;
    const std::size_t place = first > next ? first : next;
    if (place >= room(homes) - 1) { // more equal ones than the tail holds
      if (b.number == 0)
        continue;
      alloc::default_pool{}.deallocate(memory, room(homes) * sizeof(bucket), alignof(bucket));
      return false;
    }
    made[place] = b;
    next = place + (b.number != 0);
  }
  const std::size_t held = entries_;
  give_back();
  buckets_ = made;
  homes_ = homes;
  entries_ = held;
  shift_ = shift;
  return true;
}

void id_table::give_back() noexcept {
  if (buckets_ != nullptr)
    alloc::default_pool{}.deallocate(buckets_, bytes(), alignof(bucket));
  buckets_ = nullptr;
  homes_ = entries_ = 0;
}

bool id_table::in_order() const noexcept {
  std::size_t seen = 0, gap = 0; // `gap`: the first place that a run without a gap reaches
  std::uint32_t last = 0;
  for (std::size_t i = 0; i < (homes_ == 0 ? 0 : room(homes_)); ++i) {
    const bucket b = buckets_[i];
    if (b.number == 0) {
      gap = i + 1;
      continue;
    }
    if (b.hash < last || home(b.hash) > i || home(b.hash) < gap || i + 1 == room(homes_))
      return false;
    last = b.hash;
    ++seen;
  }
  return seen == entries_;
}

} // namespace vtr::quic::detail
