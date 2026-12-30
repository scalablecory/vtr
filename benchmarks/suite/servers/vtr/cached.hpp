// Rows of `cachedworld` in the program's memory, one set for all its cores: what one has read, all
// find. It keeps so many and no more; when it is full, the row that nobody asked for longest goes
// (LRU). Nothing changes that table while the server runs, so no row is ever too old.
#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <span>
#include <unordered_map>
#include <vtr/sync/guarded.hpp>

namespace shop::techempower {

template <class Row>
class recent_rows {
public:
  using shared_by_threads = void; // for net::run_on_every_core

  explicit recent_rows(std::size_t most) : rows_(most) {}

  // Calls `known(row)` for each id whose row is here, and `unknown(id)` for each other one. Both
  // run while the other cores wait, so they only write down what they are given.
  template <class Known, class Unknown>
  void look_up(std::span<const std::int32_t> ids, Known&& known, Unknown&& unknown) {
    rows_.with([&](kept& in) {
      for (const std::int32_t id : ids)
        if (const auto at = in.by_id.find(id); at != in.by_id.end()) {
          in.newest_first.splice(in.newest_first.begin(), in.newest_first, at->second);
          known(*at->second);
        } else {
          unknown(id);
        }
    });
  }

  void keep(std::span<const Row> read) {
    rows_.with([&](kept& in) {
      for (const Row& row : read) {
        if (in.by_id.contains(row.id))
          continue; // another request has read it too
        if (in.by_id.size() == in.most) {
          in.by_id.erase(in.newest_first.back().id);
          in.newest_first.pop_back();
        }
        in.newest_first.push_front(row);
        in.by_id.emplace(row.id, in.newest_first.begin());
      }
    });
  }

private:
  struct kept {
    explicit kept(std::size_t count) : most(count) {}
    std::size_t most;
    std::list<Row> newest_first;
    std::unordered_map<std::int32_t, typename std::list<Row>::iterator> by_id;
  };
  vtr::sync::guarded<kept> rows_;
};

} // namespace shop::techempower
