// Flattened device tree (Devicetree Specification 0.4, chapter 5) reader: the firmware's
// description of the machine on Arm (memory, CPUs, interrupt controller, timer, UART,
// PCIe host, PSCI). Portable and sans I/O: it reads a blob in memory, allocates nothing,
// and copies nothing out of it.
//
// The blob is untrusted input (a firmware or bootloader bug, or a corrupted image):
// `blob::parse` checks the header and walks the whole structure block once (every token,
// name and property inside the block, names NUL-terminated, string offsets inside the
// strings block, nesting at most `max_depth`, one root, FDT_END last), so the accessors
// that follow do no bounds checking of their own beyond what they read.
//
// `blob` and `node` are small values holding spans into the bytes given to `parse`, which
// must outlive them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

namespace vtr::devicetree {

enum class error : std::uint8_t {
  too_short,   // smaller than the header, or than totalsize says
  bad_magic,   // not 0xd00dfeed
  bad_version, // last compatible version above 17, or version below 16
  bad_layout,  // a block outside the blob, misaligned or overlapping the header
  bad_token,   // an unknown or misplaced token, or a truncated one
  bad_name,    // a node name or property name not NUL-terminated inside its block
  too_deep,    // nesting past max_depth
  unbalanced,  // END_NODE without BEGIN_NODE, or a node left open at FDT_END
};

[[nodiscard]] constexpr std::string_view describe(error e) noexcept {
  switch (e) {
  case error::too_short:
    return "device tree: shorter than its header or its totalsize";
  case error::bad_magic:
    return "device tree: bad magic";
  case error::bad_version:
    return "device tree: unsupported version";
  case error::bad_layout:
    return "device tree: a block lies outside the blob";
  case error::bad_token:
    return "device tree: bad structure token";
  case error::bad_name:
    return "device tree: unterminated name";
  case error::too_deep:
    return "device tree: nested too deep";
  case error::unbalanced:
    return "device tree: unbalanced nodes";
  }
  return "device tree: error";
}

inline constexpr unsigned max_depth = 32;
inline constexpr std::uint32_t magic = 0xd00dfeed;

namespace detail {
inline constexpr std::uint32_t begin_node = 1, end_node = 2, prop = 3, nop = 4, end = 9;
constexpr std::uint32_t be32(const std::byte* p) noexcept {
  return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
         std::uint32_t(p[3]);
}
constexpr std::size_t pad4(std::size_t n) noexcept { return (n + 3) & ~std::size_t{3}; }

// Whether a property value of `len` bytes, padded to 4, fits in `room` bytes. Computed in
// 64 bits whatever `Size` is: in a 32-bit size_t, pad4 of a length from 0xfffffffd up wraps
// to 0 and the check passed, leaving a ~4 GiB value span (M3 review M3A-2). Generic over
// the size type so the 32-bit case is tested on a 64-bit host.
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
    const unsigned ac = parent_address_cells_, sc = parent_size_cells_;
    if (ac == 0 || ac > 2 || sc > 2)
      return std::nullopt;
    const std::size_t per = ac + sc;
    const auto a = p->number(i * per, ac);
    if (!a)
      return std::nullopt;
    reg_entry e{*a, 0};
    if (sc) {
      const auto s = p->number(i * per + ac, sc);
      if (!s)
        return std::nullopt;
      e.size = *s;
    }
    return e;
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
  node(detail::blocks b, std::size_t props, std::string_view name, unsigned ac,
       unsigned sc) noexcept
      : b_(b), props_(props), name_(name), parent_address_cells_(ac), parent_size_cells_(sc) {}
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

class blob {
public:
  // Validates `bytes` (see the top). The bytes must outlive the blob and its nodes.
  [[nodiscard]] static std::expected<blob, error> parse(std::span<const std::byte> bytes) noexcept {
    using detail::be32;
    if (bytes.size() < 40)
      return std::unexpected(error::too_short);
    const std::byte* h = bytes.data();
    if (be32(h) != magic)
      return std::unexpected(error::bad_magic);
    const std::uint32_t total = be32(h + 4), off_struct = be32(h + 8), off_strings = be32(h + 12),
                        off_rsvmap = be32(h + 16), version = be32(h + 20), last_comp = be32(h + 24),
                        size_strings = be32(h + 32), size_struct = be32(h + 36);
    if (total > bytes.size() || total < 40)
      return std::unexpected(error::too_short);
    if (version < 16 || last_comp > 17)
      return std::unexpected(error::bad_version);
    const auto inside = [&](std::uint32_t off, std::uint32_t size) {
      return off >= 40 && off <= total && size <= total - off;
    };
    if (!inside(off_struct, size_struct) || !inside(off_strings, size_strings) ||
        (off_struct & 3) || (size_struct & 3))
      return std::unexpected(error::bad_layout);
    // The memory reservation block: 8-byte aligned pairs of 64-bit address and size,
    // ended by a pair of zeros inside the blob (Devicetree Specification 5.3).
    if (off_rsvmap < 40 || off_rsvmap > total || (off_rsvmap & 7))
      return std::unexpected(error::bad_layout);
    std::size_t rsv_entries = 0;
    for (std::uint32_t at = off_rsvmap;; at += 16, ++rsv_entries) {
      if (total - at < 16)
        return std::unexpected(error::bad_layout);
      if (be64(h + at) == 0 && be64(h + at + 8) == 0)
        break;
    }
    blob b;
    b.b_ = {bytes.subspan(off_struct, size_struct), bytes.subspan(off_strings, size_strings)};
    b.rsv_ = bytes.subspan(off_rsvmap, rsv_entries * 16);
    if (auto r = b.validate(); !r)
      return std::unexpected(r.error());
    return b;
  }

  // The i-th entry of the memory reservation block (the source's /memreserve/): memory
  // the firmware keeps for itself, which the OS must not hand out; nothing past the last.
  [[nodiscard]] std::optional<reg_entry> reservation(std::size_t i) const noexcept {
    if (i >= rsv_.size() / 16)
      return std::nullopt;
    return reg_entry{be64(rsv_.data() + 16 * i), be64(rsv_.data() + 16 * i + 8)};
  }

  [[nodiscard]] node root() const noexcept { return root_; }

  // The node at an absolute path such as "/chosen" or "/cpus/cpu@0". A component without a
  // unit address also matches a name with one (the first such sibling).
  [[nodiscard]] std::optional<node> find_path(std::string_view path) const noexcept {
    if (path.empty() || path[0] != '/')
      return std::nullopt;
    node at = root_;
    path.remove_prefix(1);
    while (!path.empty()) {
      const auto slash = path.find('/');
      const std::string_view part = path.substr(0, slash);
      path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
      if (part.empty())
        continue;
      std::optional<node> next;
      at.each_child([&](const node& c) {
        const std::string_view n = c.name();
        if (n == part ||
            (part.find('@') == std::string_view::npos && n.substr(0, n.find('@')) == part))
          next = c;
        return !next;
      });
      if (!next)
        return std::nullopt;
      at = *next;
    }
    return at;
  }

  // Every node, depth first; f(node) returns false to stop.
  template <class F>
  void each_node(F&& f) const noexcept {
    (void)walk(root_, f);
  }
  // Nodes whose compatible list contains `s`; f(node) returns false to stop.
  template <class F>
  void each_compatible(std::string_view s, F&& f) const noexcept {
    each_node([&](const node& n) { return n.compatible(s) ? f(n) : true; });
  }
  // The node whose phandle is `ph`.
  [[nodiscard]] std::optional<node> by_phandle(std::uint32_t ph) const noexcept {
    std::optional<node> found;
    each_node([&](const node& n) {
      if (n.phandle() == ph)
        found = n;
      return !found;
    });
    return found;
  }

  // --- what a driver needs from its node: where, which interrupt, which clock -------------

  // The nodes from the root down to `n`, `n` last, in `out` (at most max_depth); their
  // number, or 0 if `n` is not in this blob.
  std::size_t lineage(const node& n, std::span<node, max_depth> out) const noexcept {
    std::size_t depth = 0, found = 0;
    (void)trace(root_, n, out, depth, found);
    return found;
  }
  [[nodiscard]] std::optional<node> parent(const node& n) const noexcept {
    std::array<node, max_depth> l;
    const std::size_t k = lineage(n, l);
    if (k < 2)
      return std::nullopt;
    return l[k - 2];
  }

  // The CPU's view of the i-th `reg` entry of `n`: its address translated through the
  // `ranges` of every bus above it (Devicetree Specification 2.3.8). A bus with no
  // `ranges` does not map its children into its parent (nothing); an empty one is
  // identity. The whole entry must fall inside one range.
  [[nodiscard]] std::optional<reg_entry> cpu_reg(const node& n, std::size_t i) const noexcept {
    auto r = n.reg(i);
    if (!r)
      return std::nullopt;
    std::array<node, max_depth> l;
    const std::size_t k = lineage(n, l);
    if (k == 0)
      return std::nullopt;
    for (std::size_t b = k - 1; b-- > 1;) { // each bus between n and the root
      const auto ranges = l[b].find("ranges");
      if (!ranges)
        return std::nullopt;
      if (ranges->value.empty())
        continue;
      bool hit = false;
      for (std::size_t e = 0;; ++e) {
        const auto w = l[b].range(e);
        if (!w)
          break;
        if (r->address >= w->child && r->address - w->child < w->size &&
            r->size <= w->size - (r->address - w->child)) {
          r->address = w->parent + (r->address - w->child);
          hit = true;
          break;
        }
      }
      if (!hit)
        return std::nullopt;
    }
    return r;
  }

  // The address a DMA master at `n` puts on its bus to reach CPU physical address `phys`:
  // through the `dma-ranges` of every bus above `n`, from the root down, each taking the
  // address in its parent's space to its own (the BCM2711 nests two). A bus without
  // `dma-ranges`, or with an empty one, passes the address through (1:1); nothing if the
  // address lies outside every entry of a bus that has some.
  [[nodiscard]] std::optional<std::uint64_t> dma_address(const node& n,
                                                         std::uint64_t phys) const noexcept {
    std::array<node, max_depth> l;
    const std::size_t k = lineage(n, l);
    std::uint64_t at = phys;
    for (std::size_t b = 0; b + 1 < k; ++b) {
      const auto p = l[b].find("dma-ranges");
      if (!p || p->value.empty())
        continue;
      bool hit = false;
      for (std::size_t e = 0;; ++e) {
        const auto w = l[b].dma_range(e);
        if (!w)
          break;
        if (at >= w->parent && at - w->parent < w->size) {
          at = w->child + (at - w->parent);
          hit = true;
          break;
        }
      }
      if (!hit)
        return std::nullopt;
    }
    return at;
  }

  // The interrupt controller `n`'s interrupts go to: its `interrupt-parent`, or the
  // nearest ancestor's.
  [[nodiscard]] std::optional<node> interrupt_parent(const node& n) const noexcept {
    std::array<node, max_depth> l;
    const std::size_t k = lineage(n, l);
    for (std::size_t b = k; b-- > 0;)
      if (const auto p = l[b].find("interrupt-parent"))
        if (const auto ph = p->cell(0))
          return by_phandle(*ph);
    return std::nullopt;
  }
  // A specifier: the provider (an interrupt controller, a clock) and its cells.
  struct specifier {
    node provider;
    std::array<std::uint32_t, 4> cells{};
    unsigned count = 0;
  };
  // The i-th entry of `interrupts`, in its controller's #interrupt-cells (1 to 4).
  [[nodiscard]] std::optional<specifier> interrupt(const node& n, std::size_t i) const noexcept {
    const auto p = n.find("interrupts");
    const auto ctl = interrupt_parent(n);
    if (!p || !ctl)
      return std::nullopt;
    const auto cells = ctl->find("#interrupt-cells");
    const auto c = cells ? cells->cell(0) : std::nullopt;
    if (!c || *c == 0 || *c > 4 || (i + 1) * *c > p->cells())
      return std::nullopt;
    specifier s{*ctl, {}, *c};
    for (unsigned k = 0; k < *c; ++k)
      s.cells[k] = *p->cell(i * *c + k);
    return s;
  }
  // An interrupt through a nexus's `interrupt-map` (Devicetree Specification 2.4.3; a PCI
  // host bridge maps each slot's INTx this way): `unit` is the child's unit address in
  // the nexus's #address-cells (PCI: phys.hi, mid, lo) and `irq` its specifier in the
  // nexus's #interrupt-cells (PCI: the pin), both masked by `interrupt-map-mask` (all ones
  // without one). Each entry is child unit address, child specifier, the parent's
  // phandle, the parent's unit address in its #address-cells (none without the property)
  // and the parent's specifier in its #interrupt-cells. The first matching entry's parent
  // and specifier; nothing if none matches, the cell counts are wrong (unit and irq
  // must have the nexus's counts; at most 3 address cells, 4 interrupt cells) or an entry
  // names a parent that is not there (the rest of the map cannot be decoded).
  [[nodiscard]] std::optional<specifier>
  map_interrupt(const node& nexus, std::span<const std::uint32_t> unit,
                std::span<const std::uint32_t> irq) const noexcept {
    const auto map = nexus.find("interrupt-map");
    const auto ic = nexus.find("#interrupt-cells");
    const auto ac = nexus.find("#address-cells");
    const std::uint32_t nac = ac ? ac->cell(0).value_or(99) : 0;
    const std::uint32_t nic = ic ? ic->cell(0).value_or(99) : 99;
    if (!map || nac > 3 || nic == 0 || nic > 4 || unit.size() != nac || irq.size() != nic)
      return std::nullopt;
    const auto mask = nexus.find("interrupt-map-mask");
    const std::size_t child = std::size_t{nac} + nic;
    std::uint32_t want[7];
    for (std::size_t k = 0; k < child; ++k) {
      const std::uint32_t m = mask ? mask->cell(k).value_or(0xffffffffu) : 0xffffffffu;
      want[k] = (k < nac ? unit[k] : irq[k - nac]) & m;
    }
    for (std::size_t at = 0; at + child < map->cells();) {
      bool match = true;
      for (std::size_t k = 0; k < child; ++k) {
        const std::uint32_t m = mask ? mask->cell(k).value_or(0xffffffffu) : 0xffffffffu;
        match = match && (*map->cell(at + k) & m) == want[k];
      }
      const auto parent = by_phandle(*map->cell(at + child));
      if (!parent)
        return std::nullopt;
      const auto pa = parent->find("#address-cells");
      const auto pi = parent->find("#interrupt-cells");
      const std::uint32_t pac = pa ? pa->cell(0).value_or(99) : 0;
      const std::uint32_t pic = pi ? pi->cell(0).value_or(99) : 99;
      if (pac > 3 || pic == 0 || pic > 4)
        return std::nullopt;
      const std::size_t spec = at + child + 1 + pac;
      if (spec + pic > map->cells())
        return std::nullopt;
      if (match) {
        specifier s{*parent, {}, pic};
        for (std::uint32_t k = 0; k < pic; ++k)
          s.cells[k] = *map->cell(spec + k);
        return s;
      }
      at = spec + pic;
    }
    return std::nullopt;
  }
  // The i-th entry of `clocks`: the provider (its phandle) and its #clock-cells (0 to 4).
  [[nodiscard]] std::optional<specifier> clock(const node& n, std::size_t i) const noexcept {
    const auto p = n.find("clocks");
    if (!p)
      return std::nullopt;
    std::size_t at = 0;
    for (std::size_t k = 0;; ++k) {
      const auto ph = p->cell(at);
      if (!ph)
        return std::nullopt;
      const auto prov = by_phandle(*ph);
      if (!prov)
        return std::nullopt;
      const auto cc = prov->find("#clock-cells");
      const auto c = cc ? cc->cell(0) : std::optional<std::uint32_t>(0);
      if (!c || *c > 4 || at + 1 + *c > p->cells())
        return std::nullopt;
      if (k == i) {
        specifier s{*prov, {}, *c};
        for (unsigned j = 0; j < *c; ++j)
          s.cells[j] = *p->cell(at + 1 + j);
        return s;
      }
      at += 1 + *c;
    }
  }
  // The rate of `n`'s i-th clock: a provider's `clock-frequency`, or, for a provider
  // without one (a gate, as the BCM2835 AUX block), its own first clock's, at most
  // max_depth providers up.
  [[nodiscard]] std::optional<std::uint64_t> clock_rate(const node& n,
                                                        std::size_t i) const noexcept {
    auto s = clock(n, i);
    for (unsigned hop = 0; s && hop < max_depth; ++hop) {
      if (const auto f = s->provider.find("clock-frequency")) {
        if (f->cells() == 2)
          return f->number(0, 2);
        if (const auto v = f->cell(0))
          return *v;
        return std::nullopt;
      }
      s = clock(s->provider, 0);
    }
    return std::nullopt;
  }

  // A path, or an alias (`serial0`), up to an options ':' (as /chosen stdout-path has).
  [[nodiscard]] std::optional<node> resolve(std::string_view path) const noexcept {
    path = path.substr(0, path.find(':'));
    if (!path.empty() && path[0] != '/') {
      const auto aliases = find_path("/aliases");
      const auto a = aliases ? aliases->find(path) : std::nullopt;
      const auto s = a ? a->string() : std::nullopt;
      if (!s || s->empty() || (*s)[0] != '/')
        return std::nullopt;
      path = *s;
    }
    return find_path(path);
  }

private:
  bool trace(const node& at, const node& want, std::span<node, max_depth> out, std::size_t& depth,
             std::size_t& found) const noexcept {
    if (depth >= max_depth)
      return false;
    out[depth++] = at;
    if (at == want) {
      found = depth;
      return true;
    }
    bool hit = false;
    at.each_child([&](const node& c) { return !(hit = trace(c, want, out, depth, found)); });
    if (!hit)
      --depth;
    return hit;
  }
  blob() = default;

  // One pass over the structure block (see the top).
  [[nodiscard]] std::expected<void, error> validate() noexcept {
    using detail::be32;
    using detail::pad4;
    const auto st = b_.structure;
    const std::size_t n = st.size();
    const std::string_view strs(reinterpret_cast<const char*>(b_.strings.data()),
                                b_.strings.size());
    std::size_t off = 0;
    unsigned depth = 0;
    bool seen_root = false;
    for (;;) {
      if (off + 4 > n)
        return std::unexpected(error::bad_token);
      const std::uint32_t kind = be32(st.data() + off);
      if (kind == detail::begin_node) {
        if (depth == 0 && seen_root)
          return std::unexpected(error::bad_token); // a second root
        const std::string_view rest(reinterpret_cast<const char*>(st.data() + off + 4),
                                    n - off - 4);
        const auto z = rest.find('\0');
        if (z == std::string_view::npos)
          return std::unexpected(error::bad_name);
        const std::size_t next = off + 4 + pad4(z + 1);
        if (next > n)
          return std::unexpected(error::bad_token);
        if (depth == 0) {
          seen_root = true;
          root_ = node(b_, next, rest.substr(0, z), 2, 1);
        }
        if (++depth > max_depth)
          return std::unexpected(error::too_deep);
        off = next;
      } else if (kind == detail::end_node) {
        if (depth == 0)
          return std::unexpected(error::unbalanced);
        --depth;
        off += 4;
      } else if (kind == detail::prop) {
        if (depth == 0 || off + 12 > n)
          return std::unexpected(error::bad_token);
        const std::uint32_t len = be32(st.data() + off + 4), nameoff = be32(st.data() + off + 8);
        if (!detail::value_fits(len, n - off - 12))
          return std::unexpected(error::bad_token);
        if (nameoff >= strs.size() || strs.substr(nameoff).find('\0') == std::string_view::npos)
          return std::unexpected(error::bad_name);
        off += 12 + pad4(len);
      } else if (kind == detail::nop) {
        off += 4;
      } else if (kind == detail::end) {
        if (depth != 0 || !seen_root)
          return std::unexpected(error::unbalanced);
        return {};
      } else {
        return std::unexpected(error::bad_token);
      }
    }
  }

  template <class F>
  static bool walk(const node& n, F& f) noexcept {
    if (!f(n))
      return false;
    bool go = true;
    n.each_child([&](const node& c) { return go = walk(c, f); });
    return go;
  }

  static constexpr std::uint64_t be64(const std::byte* p) noexcept {
    return (std::uint64_t{detail::be32(p)} << 32) | detail::be32(p + 4);
  }

  detail::blocks b_;
  std::span<const std::byte> rsv_; // the reservation entries, the terminator excluded
  node root_;
};

} // namespace vtr::devicetree
