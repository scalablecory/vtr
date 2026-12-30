// Rows of `cachedworld` in the program's memory, one set for all its cores: what one has read, all
// find. It keeps so many and no more; when it is full, the row that nobody asked for longest goes
// (LRU). Nothing changes that table while the server runs, so no row is ever too old.
//
// By hand, and in arrays: vtr has no such cache, and an image (image.cpp) no std::unordered_map.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/sync/guarded.hpp>

namespace shop::techempower {

template <class Row, std::size_t Most>
class recent_rows {
public:
  using shared_by_threads = void; // for net::run_on_every_core

  // Calls `known(row)` for each id whose row is here, and `unknown(id)` for each other one. Both
  // run while the other cores wait, so they only write down what they are given.
  template <class Known, class Unknown>
  void look_up(std::span<const std::int32_t> ids, Known&& known, Unknown&& unknown) {
    rows_.with([&](kept& in) {
      for (const std::int32_t id : ids)
        if (const std::uint32_t at = in.find(id); at != none) {
          in.is_newest(at);
          known(std::as_const(in.places[at].row));
        } else {
          unknown(id);
        }
    });
  }

  void keep(std::span<const Row> read) {
    rows_.with([&](kept& in) {
      for (const Row& row : read)
        if (in.find(row.id) == none) // else another request has read it too
          in.add(row);
    });
  }

private:
  static constexpr std::uint32_t none = ~std::uint32_t{0}; // no place
  static constexpr std::size_t lists = std::bit_ceil(Most);

  struct place {
    Row row;
    std::uint32_t next;         // in the list of its id
    std::uint32_t newer, older; // by the time when somebody asked for it last
  };
  struct kept {
    std::array<place, Most> places; // the first `count` have a row
    std::array<std::uint32_t, lists> first;
    std::size_t count = 0;
    std::uint32_t newest = none, oldest = none;

    kept() { first.fill(none); }

    std::uint32_t& list_of(std::int32_t id) noexcept {
      return first[static_cast<std::uint32_t>(id) % lists];
    }
    std::uint32_t find(std::int32_t id) noexcept {
      std::uint32_t at = list_of(id);
      while (at != none && places[at].row.id != id)
        at = places[at].next;
      return at;
    }
    void add(const Row& row) noexcept {
      const std::uint32_t at = count < Most ? static_cast<std::uint32_t>(count++) : forget_oldest();
      std::uint32_t& list = list_of(row.id);
      places[at] = {.row = row, .next = std::exchange(list, at), .newer = none, .older = none};
      link(at);
    }
    // The place that is free then.
    std::uint32_t forget_oldest() noexcept {
      const std::uint32_t at = oldest;
      unlink(at);
      std::uint32_t* to = &list_of(places[at].row.id);
      while (*to != at)
        to = &places[*to].next;
      *to = places[at].next;
      return at;
    }
    void is_newest(std::uint32_t at) noexcept {
      unlink(at);
      link(at);
    }
    void link(std::uint32_t at) noexcept {
      places[at].newer = none;
      places[at].older = newest;
      (newest == none ? oldest : places[newest].newer) = at;
      newest = at;
    }
    void unlink(std::uint32_t at) noexcept {
      const place& it = places[at];
      (it.newer == none ? newest : places[it.newer].older) = it.older;
      (it.older == none ? oldest : places[it.older].newer) = it.newer;
    }
  };
  vtr::sync::guarded<kept> rows_;
};

} // namespace shop::techempower
