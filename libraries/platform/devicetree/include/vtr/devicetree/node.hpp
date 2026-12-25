// A node of a device tree and its properties: what devicetree.hpp's `blob` gives. Both are
// small values that point into the tree's bytes, which must outlive them. They come only out
// of a blob that `blob::parse` has checked, so they do no bounds checking of their own
// beyond what they read.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace vtr::devicetree {

inline constexpr unsigned max_depth = 32;

// Which nodes node::children, blob::nodes and blob::compatible give. A node is in use if it
// has no `status`, or one of `okay`; a node that is not hides those below it.
enum class selection : std::uint8_t { in_use, every };
// All of them. So a program finds a device that the firmware keeps for itself, which has
// `status = "disabled"` (UEFI marks its clock so on QEMU's `virt`).
inline constexpr selection every = selection::every;

class node_range; // node_range.hpp

namespace detail {
inline constexpr std::uint32_t begin_node = 1, end_node = 2, prop = 3, nop = 4, end = 9;
constexpr std::uint32_t be32(const std::byte* p) noexcept {
  return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
         std::uint32_t(p[3]);
}
constexpr std::size_t pad4(std::size_t n) noexcept { return (n + 3) & ~std::size_t{3}; }

// Whether a property value of `len` bytes, padded to 4, fits in `room` bytes. Computed in
// 64 bits whatever `Size` is: in a 32-bit size_t, pad4 of a length from 0xfffffffd up wraps
// to 0, and the value span would be some 4 GiB long. Generic over the size type so that
// the 32-bit case is tested on a 64-bit host.
template <class Size>
constexpr bool value_fits(std::uint32_t len, Size room) noexcept {
  return ((std::uint64_t{len} + 3) & ~std::uint64_t{3}) <= std::uint64_t{room};
}

struct token {
  std::uint32_t kind = 0;
  std::size_t next = 0;             // offset of the following token
  std::string_view name;            // BEGIN_NODE: the node's name; PROP: the property's
  std::span<const std::byte> value; // PROP
};

// The structure and strings blocks of a validated blob.
struct blocks {
  std::span<const std::byte> structure, strings;

  // Decodes the token at `off` (validated by blob::parse, so in bounds).
  [[nodiscard]] token at(std::size_t off) const noexcept {
    token t;
    t.kind = be32(structure.data() + off);
    if (t.kind == begin_node) {
      const std::string_view rest(reinterpret_cast<const char*>(structure.data() + off + 4),
                                  structure.size() - off - 4);
      t.name = rest.substr(0, rest.find('\0'));
      t.next = off + 4 + pad4(t.name.size() + 1);
    } else if (t.kind == prop) {
      const std::uint32_t len = be32(structure.data() + off + 4);
      const std::uint32_t nameoff = be32(structure.data() + off + 8);
      t.value = structure.subspan(off + 12, len);
      const std::string_view strs(reinterpret_cast<const char*>(strings.data()), strings.size());
      t.name = strs.substr(nameoff, strs.substr(nameoff).find('\0'));
      t.next = off + 12 + pad4(len);
    } else {
      t.next = off + 4;
    }
    return t;
  }
};
} // namespace detail

// A property's value: big-endian cells, strings or bytes.
struct property {
  std::string_view name;
  std::span<const std::byte> value;

  [[nodiscard]] std::size_t cells() const noexcept { return value.size() / 4; }
  [[nodiscard]] std::optional<std::uint32_t> cell(std::size_t i) const noexcept {
    if (i >= cells())
      return std::nullopt;
    return detail::be32(value.data() + 4 * i);
  }
  // A number of `n` cells (1 or 2) starting at cell `i`.
  [[nodiscard]] std::optional<std::uint64_t> number(std::size_t i, unsigned n) const noexcept {
    if (n == 0 || n > 2 || i + n > cells())
      return std::nullopt;
    std::uint64_t v = 0;
    for (unsigned k = 0; k < n; ++k)
      v = (v << 32) | detail::be32(value.data() + 4 * (i + k));
    return v;
  }
  // The first string of a string or string list (nullopt if not NUL-terminated).
  [[nodiscard]] std::optional<std::string_view> string() const noexcept {
    const std::string_view s(reinterpret_cast<const char*>(value.data()), value.size());
    const auto z = s.find('\0');
    if (z == std::string_view::npos)
      return std::nullopt;
    return s.substr(0, z);
  }
  // Whether the string list contains `s` (compatible).
  [[nodiscard]] bool has_string(std::string_view s) const noexcept {
    std::string_view rest(reinterpret_cast<const char*>(value.data()), value.size());
    while (!rest.empty()) {
      const auto z = rest.find('\0');
      if (z == std::string_view::npos)
        return false;
      if (rest.substr(0, z) == s)
        return true;
      rest.remove_prefix(z + 1);
    }
    return false;
  }
};

// One entry of `reg` or of the memory reservation block.
struct reg_entry {
  std::uint64_t address = 0, size = 0;
};

// One entry of `ranges`: child [child, child + size) is parent [parent, parent + size).
// A three-cell child address (PCI: phys.hi, phys.mid, phys.lo) puts its first cell in
// `child_hi` (the PCI space code is bits 24-25) and the other two in `child`.
struct range_entry {
  std::uint32_t child_hi = 0;
  std::uint64_t child = 0, parent = 0, size = 0;
};

// A node, with the address and size cell counts its parent gives it (for `reg`).
class node {
public:
  // An empty node (no properties, no children), to fill arrays of them.
  node() = default;
  [[nodiscard]] std::string_view name() const noexcept { return name_; }
  [[nodiscard]] std::optional<property> find(std::string_view prop_name) const noexcept {
    std::optional<property> r;
    each_property([&](const property& p) {
      if (p.name == prop_name)
        r = p;
      return !r;
    });
    return r;
  }
  // The first string of a property. Empty if the node does not have it, or if it is no text:
  // `find` tells those apart.
  [[nodiscard]] std::string_view text(std::string_view prop_name) const noexcept {
    const auto found = find(prop_name);
    return found ? found->string().value_or(std::string_view{}) : std::string_view{};
  }
  // Whether its `status` lets a program use it: it has none, or `okay` (`ok` in old trees).
  // A node above it may still say otherwise.
  [[nodiscard]] bool in_use() const noexcept {
    const auto status = find("status");
    const auto word = status ? status->string() : std::optional<std::string_view>("okay");
    return word == "okay" || word == "ok";
  }
  // Direct children, in order, for a `for` loop.
  [[nodiscard]] node_range children(selection which = selection::in_use) const noexcept;
  // Every property, in order; f(property) returns false to stop.
  template <class F>
  void each_property(F&& f) const noexcept {
    if (b_.structure.empty())
      return; // an empty node
    std::size_t off = props_;
    for (;;) {
      const auto t = b_.at(off);
      if (t.kind == detail::prop) {
        if (!f(property{t.name, t.value}))
          return;
      } else if (t.kind != detail::nop) {
        return; // the first child or the node's end: properties come first
      }
      off = t.next;
    }
  }
  // Direct children, in order; f(node) returns false to stop.
  template <class F>
  void each_child(F&& f) const noexcept {
    if (b_.structure.empty())
      return;
    std::size_t off = props_;
    const unsigned ac = address_cells(), sc = size_cells();
    for (;;) {
      const auto t = b_.at(off);
      if (t.kind == detail::begin_node) {
        const node c(b_, t.next, t.name, ac, sc);
        if (!f(c))
          return;
        off = c.end_offset();
      } else if (t.kind == detail::end_node || t.kind == detail::end) {
        return;
      } else {
        off = t.next;
      }
    }
  }
  // The i-th (address, size) pair of `reg`, decoded with the parent's #address-cells and
  // #size-cells (2 and 1 when absent, as the specification says).
  [[nodiscard]] std::optional<reg_entry> reg(std::size_t i) const noexcept {
    const auto p = find("reg");
    if (!p)
      return std::nullopt;
    return reg_in(*p, i);
  }
  // The i-th entry of `ranges`: the child address in this node's #address-cells (1 to 3),
  // the parent address in the parent's (1 or 2), the size in this node's #size-cells (1
  // or 2). Nothing past the last entry, for cell counts outside those, or for an empty
  // `ranges` (identity: no translation to read).
  [[nodiscard]] std::optional<range_entry> range(std::size_t i) const noexcept {
    return range_of("ranges", i);
  }
  // The i-th entry of `dma-ranges`, decoded as `ranges` is: the child address is what the
  // bus's DMA masters put on the bus, the parent address the memory it reaches.
  [[nodiscard]] std::optional<range_entry> dma_range(std::size_t i) const noexcept {
    return range_of("dma-ranges", i);
  }
  [[nodiscard]] std::optional<range_entry> range_of(std::string_view prop_name,
                                                    std::size_t i) const noexcept {
    const auto p = find(prop_name);
    if (!p)
      return std::nullopt;
    const unsigned cac = address_cells(), pac = parent_address_cells_, sc = size_cells();
    if (cac == 0 || cac > 3 || pac == 0 || pac > 2 || sc == 0 || sc > 2)
      return std::nullopt;
    const std::size_t per = std::size_t{cac} + pac + sc;
    if (i >= p->cells() / per)
      return std::nullopt;
    const std::size_t at = i * per;
    range_entry e;
    const unsigned low = cac == 3 ? 2 : cac;
    if (cac == 3)
      e.child_hi = *p->cell(at);
    e.child = *p->number(at + cac - low, low);
    e.parent = *p->number(at + cac, pac);
    e.size = *p->number(at + cac + pac, sc);
    return e;
  }
  [[nodiscard]] bool compatible(std::string_view s) const noexcept {
    const auto p = find("compatible");
    return p && p->has_string(s);
  }
  // This node's own cell counts, for its children.
  [[nodiscard]] unsigned address_cells() const noexcept { return cells("#address-cells", 2); }
  [[nodiscard]] unsigned size_cells() const noexcept { return cells("#size-cells", 1); }
  [[nodiscard]] std::optional<std::uint32_t> phandle() const noexcept {
    const auto p = find("phandle");
    return p ? p->cell(0) : std::nullopt;
  }
  [[nodiscard]] unsigned parent_address_cells() const noexcept { return parent_address_cells_; }
  [[nodiscard]] unsigned parent_size_cells() const noexcept { return parent_size_cells_; }
  // The same node of the same blob.
  friend bool operator==(const node& a, const node& b) noexcept {
    return a.props_ == b.props_ && a.b_.structure.data() == b.b_.structure.data();
  }

private:
  friend class blob;
  friend class node_range;
  friend class memory_range;
  node(detail::blocks b, std::size_t props, std::string_view name, unsigned ac,
       unsigned sc) noexcept
      : b_(b), props_(props), name_(name), parent_address_cells_(ac), parent_size_cells_(sc) {}
  // reg(i) of a property that was found already: a loop over its entries does not look for
  // it again each time. Always inlined: a function of its own would add to each image.
  [[nodiscard, gnu::always_inline]] std::optional<reg_entry>
  reg_in(const property& list, std::size_t index) const noexcept {
    const unsigned ac = parent_address_cells_, sc = parent_size_cells_;
    if (ac == 0 || ac > 2 || sc > 2)
      return std::nullopt;
    const std::size_t per = ac + sc;
    const auto a = list.number(index * per, ac);
    if (!a)
      return std::nullopt;
    reg_entry e{*a, 0};
    if (sc) {
      const auto s = list.number(index * per + ac, sc);
      if (!s)
        return std::nullopt;
      e.size = *s;
    }
    return e;
  }
  [[nodiscard]] unsigned cells(std::string_view n, unsigned dflt) const noexcept {
    const auto p = find(n);
    const auto v = p ? p->cell(0) : std::nullopt;
    return v && *v <= 4 ? *v : dflt;
  }
  // The offset just past this node's END_NODE.
  [[nodiscard]] std::size_t end_offset() const noexcept {
    std::size_t off = props_;
    unsigned depth = 1;
    for (;;) {
      const auto t = b_.at(off);
      if (t.kind == detail::begin_node)
        ++depth;
      else if (t.kind == detail::end_node && --depth == 0)
        return t.next;
      else if (t.kind == detail::end)
        return off;
      off = t.next;
    }
  }
  detail::blocks b_;
  std::size_t props_ = 0; // offset (in the structure block) of the first token after the name
  std::string_view name_;
  unsigned parent_address_cells_ = 2, parent_size_cells_ = 1;
};

} // namespace vtr::devicetree
