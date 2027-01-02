// The streams of a connection by their ID, however many there are: a tree whose links lie in the
// records themselves, so it takes no memory and has no size. A record stands where the bits of its
// ID lead, the lowest first, at the first free place on that way: with n streams that follow each
// other some log2(n) steps, and never more than 31, whatever IDs a peer chooses.
//
// A record is any struct with the members `id` (a std::uint32_t) and `below` (two pointers to
// records, this tree's own). Used by connection for its streams and for those it has reset, and by
// the server for its requests.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/core/panic.hpp>

namespace vtr::http2::detail {

template <class Record>
class stream_tree {
public:
  stream_tree() noexcept = default;
  stream_tree(const stream_tree&) = delete;
  stream_tree& operator=(const stream_tree&) = delete;
  // The records are their owner's: take them out first.
  ~stream_tree() { VTR_ASSERT(root_ == nullptr); }

  // The record of stream `id`; null when none is in.
  [[nodiscard]] Record* find(std::uint32_t id) const noexcept {
    if (last_ != nullptr && last_->id == id) // most ask for one stream several times
      return last_;
    std::uint32_t way = id >> 1; // (one side's streams share the lowest bit)
    for (Record* r = root_; r != nullptr; r = r->below[way & 1], way >>= 1)
      if (r->id == id)
        return last_ = r;
    return nullptr;
  }
  // `r`, which has its `id`, is in from here on. It stays where it is until it is taken out.
  void insert(Record& r) noexcept {
    r.below[0] = r.below[1] = nullptr;
    Record** at = &root_;
    for (std::uint32_t way = r.id >> 1; *at != nullptr; way >>= 1)
      at = &(*at)->below[way & 1];
    *at = last_ = &r;
    ++count_;
  }
  // `r` is in, and no longer after this.
  void erase(Record& r) noexcept {
    Record** at = &root_;
    for (std::uint32_t way = r.id >> 1; *at != &r; way >>= 1)
      at = &(*at)->below[way & 1];
    // Any record below may stand in its place: their ways all lead through it. One with nothing
    // below it is moved there.
    Record** end = at;
    while ((*end)->below[0] != nullptr || (*end)->below[1] != nullptr)
      end = &(*end)->below[(*end)->below[0] == nullptr ? 1 : 0];
    Record* const moved = *end;
    *end = nullptr;
    if (moved != &r) {
      moved->below[0] = r.below[0];
      moved->below[1] = r.below[1];
      *at = moved;
    }
    if (last_ == &r)
      last_ = nullptr;
    --count_;
  }
  [[nodiscard]] std::uint32_t size() const noexcept { return count_; }
  // One of them; null when none is in.
  [[nodiscard]] Record* any() const noexcept { return root_; }
  // Calls f(Record&) for each, in no order. `f` may not take one out.
  template <class F>
  void for_each(F f) const {
    Record* later[32]; // one for each step down
    std::size_t waiting = 0;
    for (Record* r = root_; r != nullptr;) {
      Record* const other = r->below[1];
      Record* next = r->below[0];
      f(*r);
      if (next == nullptr)
        next = other;
      else if (other != nullptr)
        later[waiting++] = other;
      r = next != nullptr || waiting == 0 ? next : later[--waiting];
    }
  }

private:
  Record* root_ = nullptr;
  mutable Record* last_ = nullptr; // the one found or put in last
  std::uint32_t count_ = 0;
};

} // namespace vtr::http2::detail
