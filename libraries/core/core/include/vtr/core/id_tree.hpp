// Records found by a number that somebody else chooses, a connection's streams by their ID,
// however many there are: a tree whose links lie in the records themselves, so it takes no memory
// and has no size. A record stands where the bits of its ID lead, the lowest first, at the first
// free place on that way: with n IDs that follow each other some log2(n) steps, and never more than
// an ID has bits, whatever IDs a peer chooses.
//
// A record is any struct with the members `id` (an `Id`, unsigned) and `below` (two pointers to
// records, this tree's own). No ID is in twice. For one core.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/core/panic.hpp>

namespace vtr {

// `Shift`: the lowest bits of an ID that its neighbors share (which side opened the stream), which
// tell nothing apart.
template <class Record, class Id = std::uint32_t, unsigned Shift = 1>
class id_tree {
public:
  id_tree() noexcept = default;
  id_tree(const id_tree&) = delete;
  id_tree& operator=(const id_tree&) = delete;
  // The records are their owner's: take them out first.
  ~id_tree() { VTR_ASSERT(root_ == nullptr); }

  // The record of `id`; null when none is in.
  [[nodiscard]] Record* find(Id id) const noexcept {
    if (last_ != nullptr && last_->id == id) // most ask for one several times
      return last_;
    Id way = id >> Shift;
    for (Record* r = root_; r != nullptr; r = r->below[way & 1], way >>= 1)
      if (r->id == id)
        return last_ = r;
    return nullptr;
  }
  // `record`, which has its `id`, is in from here on. It stays where it is until it is taken out.
  void insert(Record& record) noexcept {
    record.below[0] = record.below[1] = nullptr;
    Record** at = &root_;
    for (Id way = record.id >> Shift; *at != nullptr; way >>= 1)
      at = &(*at)->below[way & 1];
    *at = last_ = &record;
    ++count_;
  }
  // `record` is in, and no longer after this.
  void erase(Record& record) noexcept {
    Record** at = &root_;
    for (Id way = record.id >> Shift; *at != &record; way >>= 1)
      at = &(*at)->below[way & 1];
    // Any record below may stand in its place: their ways all lead through it. One with nothing
    // below it is moved there.
    Record** end = at;
    while ((*end)->below[0] != nullptr || (*end)->below[1] != nullptr)
      end = &(*end)->below[(*end)->below[0] == nullptr ? 1 : 0];
    Record* const moved = *end;
    *end = nullptr;
    if (moved != &record) {
      moved->below[0] = record.below[0];
      moved->below[1] = record.below[1];
      *at = moved;
    }
    if (last_ == &record)
      last_ = nullptr;
    --count_;
  }
  [[nodiscard]] std::uint32_t size() const noexcept { return count_; }
  // One of them; null when none is in.
  [[nodiscard]] Record* any() const noexcept { return root_; }
  // Calls visit(Record&) for each, in no order. It may not take one out.
  template <class Visit>
  void for_each(Visit visit) const {
    Record* later[sizeof(Id) * 8]; // one for each step down
    std::size_t waiting = 0;
    for (Record* r = root_; r != nullptr;) {
      Record* const other = r->below[1];
      Record* next = r->below[0];
      visit(*r);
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

} // namespace vtr
