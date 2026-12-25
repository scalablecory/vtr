// The nodes of a tree for a `for` loop: what blob::nodes, blob::compatible and
// node::children give. Included by devicetree.hpp, at its end.
//
// Nothing is allocated. The nodes and the range point into the tree's bytes, which must
// outlive them. A whole loop reads each byte of the tree a fixed number of times.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>
#include <vtr/devicetree/devicetree.hpp>

namespace vtr::devicetree {

// Some nodes at or below one, in the order of the tree.
class node_range {
public:
  // At one node, or at the end. Forward only.
  class iterator {
  public:
    using value_type = node;
    using difference_type = std::ptrdiff_t;

    iterator() = default;
    [[nodiscard]] node operator*() const noexcept { return at_; }
    iterator& operator++() noexcept {
      next();
      return *this;
    }
    iterator operator++(int) noexcept {
      const iterator old = *this;
      next();
      return old;
    }
    friend bool operator==(const iterator& a, const iterator& b) noexcept {
      return a.open_ == b.open_ && a.at_ == b.at_;
    }
    friend bool operator==(const iterator& here, std::default_sentinel_t) noexcept {
      return here.open_ == 0;
    }

  private:
    friend class node_range;
    void next() noexcept;
    void enter(const node& in) noexcept {
      cells_[open_++] = static_cast<std::uint8_t>(in.address_cells() << 4 | in.size_cells());
    }
    [[nodiscard]] bool wanted(const node& candidate) const noexcept {
      return !name_ || candidate.compatible(*name_);
    }

    node at_;                                     // what `*` gives; empty at the end
    std::size_t offset_ = 0;                      // of the next token to look at
    std::array<std::uint8_t, max_depth> cells_{}; // the two counts of each open node
    unsigned open_ = 0;                           // nodes begun and not ended; 0 at the end
    std::optional<std::string_view> name_;        // only nodes compatible with it, if set
    bool every_ = false;                          // nodes that are not in use too
    bool below_ = false;                          // children's children too
  };

  [[nodiscard]] iterator begin() const noexcept;
  [[nodiscard]] static std::default_sentinel_t end() noexcept { return {}; }

private:
  friend class node;
  friend class blob;
  node_range(const node& start, selection which, bool below,
             std::optional<std::string_view> name) noexcept
      : start_(start), name_(name), which_(which), below_(below) {}

  node start_;                           // given itself only with below_
  std::optional<std::string_view> name_; // as in the iterator
  selection which_;
  bool below_; // the start and all below it, or its children
};

inline node_range::iterator node_range::begin() const noexcept {
  iterator first;
  if (start_.b_.structure.empty())
    return first; // an empty node
  first.every_ = which_ == every;
  first.below_ = below_;
  first.name_ = name_;
  if (below_ && !first.every_ && !start_.in_use())
    return first;
  first.offset_ = start_.props_;
  first.enter(start_);
  first.at_ = start_;
  if (!below_ || !first.wanted(start_))
    first.next();
  return first;
}

inline void node_range::iterator::next() noexcept {
  const detail::blocks blocks = at_.b_;
  while (open_ != 0) {
    const auto token = blocks.at(offset_);
    if (token.kind == detail::begin_node) {
      const std::uint8_t cells = cells_[open_ - 1];
      const node found(blocks, token.next, token.name, cells >> 4, cells & 15);
      if (!every_ && !found.in_use()) {
        offset_ = found.end_offset(); // and what is below it
        continue;
      }
      if (below_) {
        enter(found);
        offset_ = token.next;
      } else {
        offset_ = found.end_offset();
      }
      if (wanted(found)) {
        at_ = found;
        return;
      }
    } else if (token.kind == detail::end_node) {
      offset_ = token.next;
      --open_;
    } else {
      offset_ = token.next;
    }
  }
  at_ = node();
}

inline node_range node::children(selection which) const noexcept {
  return {*this, which, false, std::nullopt};
}
inline node_range blob::nodes(selection which) const noexcept {
  return {root_, which, true, std::nullopt};
}
inline node_range blob::compatible(std::string_view name, selection which) const noexcept {
  return {root_, which, true, name};
}

} // namespace vtr::devicetree
