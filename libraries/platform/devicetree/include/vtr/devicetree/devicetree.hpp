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
#include <type_traits>
#include <vtr/devicetree/error.hpp> // IWYU pragma: export
#include <vtr/devicetree/node.hpp>  // IWYU pragma: export

namespace vtr::devicetree {

inline constexpr std::uint32_t magic = 0xd00dfeed;

// In board.hpp, which this header includes at its end.
class memory_range;
enum class memory_error : std::uint8_t;
template <std::size_t Room>
class memory_pieces;
struct memory;
struct cpu;
struct cpu_list;
struct console_port;

namespace detail {
struct no_steps;
} // namespace detail

// A tree that was checked, and the questions to it.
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
    std::uint32_t rsv_entries = 0;
    for (std::uint32_t at = off_rsvmap;; at += 16, ++rsv_entries) {
      if (total - at < 16)
        return std::unexpected(error::bad_layout);
      if (be64(h + at) == 0 && be64(h + at + 8) == 0)
        break;
    }
    blob b;
    b.b_ = {bytes.subspan(off_struct, size_struct), bytes.subspan(off_strings, size_strings)};
    b.start_ = h;
    b.reserved_at_ = off_rsvmap;
    b.reserved_ = rsv_entries;
    if (auto r = b.validate(); !r)
      return std::unexpected(r.error());
    return b;
  }

  // The tree at a boot loader's pointer: `parse`, with the size that the tree says itself.
  // A size above `limit` is refused (`too_short`: the tree does not end within it) before
  // anything behind the header is read. The caller vouches that `limit` bytes can be read
  // there; 2 MiB is the most that Linux takes on AArch64. Null, or an address that is no
  // multiple of 8, is no tree (`bad_magic`).
  [[nodiscard]] static std::expected<blob, error> at(const std::byte* address,
                                                     std::size_t limit) noexcept;
  // The tree's own place, header included.
  [[nodiscard]] devicetree::memory where() const noexcept;

  // --- the board, a question each ---------------------------------------------------------

  // Every node in use, the root first, each before its children, for a `for` loop.
  [[nodiscard]] node_range nodes(selection which = selection::in_use) const noexcept;
  // The nodes in use whose `compatible` lists `name`, in that order.
  [[nodiscard]] node_range compatible(std::string_view name,
                                      selection which = selection::in_use) const noexcept;
  // The memory that the board has: the entries of the root's memory nodes in use, as the
  // tree has them, without empty ones. The firmware may be in it, and so is this program.
  [[nodiscard]] memory_range memory() const noexcept;
  // The same less what somebody holds: the header's reservations, the `reg` of each child
  // of /reserved-memory (whatever its `status`), and `also`, the caller's own: its image,
  // and where() while it reads the tree. In the order of the addresses, to the byte: no
  // piece is rounded to pages. A reservation that no window of /reserved-memory translates
  // is taken as it is written.
  // Refuses with `too_many` if the answer would at any time have more than `Room` pieces,
  // or if there are more such windows than that, and with `bad_reservation` if a
  // reservation cannot be read. For each entry of the tree it looks at no more than `Room`
  // pieces and `Room` windows; `step`, for a test only, is called for each.
  template <std::size_t Room = 64, class Step = detail::no_steps>
  [[nodiscard]] std::expected<memory_pieces<Room>, memory_error>
  usable_memory(std::span<const devicetree::memory> also = {}, Step step = {}) const noexcept;
  // The children of /cpus that are processors, whatever their `status`, each number once,
  // in `out`.
  [[nodiscard]] cpu_list cpus(std::span<cpu> out) const noexcept;
  // The node that /chosen's `stdout-path` names, in use or not, and the options behind it;
  // nothing if the tree names none.
  [[nodiscard]] std::optional<console_port> console() const noexcept;

  // The i-th entry of the memory reservation block (the source's /memreserve/): memory
  // the firmware keeps for itself, which the OS must not hand out; nothing past the last.
  [[nodiscard]] std::optional<reg_entry> reservation(std::size_t i) const noexcept {
    if (i >= reserved_)
      return std::nullopt;
    const std::byte* const entry = start_ + reserved_at_ + 16 * i;
    return reg_entry{be64(entry), be64(entry + 8)};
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
    std::array<node, max_depth> line;
    const std::size_t k = lineage(n, line);
    if (k < 2)
      return std::nullopt;
    return line[k - 2];
  }

  // The CPU's view of the i-th `reg` entry of `n`: its address translated through the
  // `ranges` of every bus above it (Devicetree Specification 2.3.8). A bus with no
  // `ranges` does not map its children into its parent (nothing); an empty one is
  // identity. The whole entry must fall inside one range.
  [[nodiscard]] std::optional<reg_entry> cpu_reg(const node& n, std::size_t i) const noexcept {
    auto r = n.reg(i);
    if (!r)
      return std::nullopt;
    std::array<node, max_depth> line;
    const std::size_t k = lineage(n, line);
    if (k == 0)
      return std::nullopt;
    for (std::size_t b = k - 1; b-- > 1;) { // each bus between n and the root
      const auto ranges = line[b].find("ranges");
      if (!ranges)
        return std::nullopt;
      if (ranges->value.empty())
        continue;
      bool hit = false;
      for (std::size_t e = 0;; ++e) {
        const auto w = line[b].range(e);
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
    return dma_window(n, phys, std::integral_constant<std::uint64_t, 1>{});
  }
  // The same for all of a buffer: nothing unless one entry of each such bus has it whole. A
  // size of 0 is asked as 1.
  [[nodiscard]] std::optional<std::uint64_t> dma_address(const node& device, std::uint64_t phys,
                                                         std::uint64_t size) const noexcept {
    size += size == 0;
    if (phys + (size - 1) < phys)
      return std::nullopt; // past the last address
    return dma_window(device, phys, size);
  }

  // The node that `n`'s `interrupts` are for, an interrupt controller or a nexus: from `n`
  // on, to the node an `interrupt-parent` names or else to the parent in the tree, until
  // one with `#interrupt-cells` (Devicetree Specification 2.4.1). At most max_depth steps
  // by phandle.
  [[nodiscard]] std::optional<node> interrupt_parent(const node& n) const noexcept;
  // A specifier: the provider (an interrupt controller, a clock) and its cells.
  struct specifier {
    node provider;
    std::array<std::uint32_t, 4> cells{};
    unsigned count = 0;
  };
  // `n`'s i-th interrupt: the controller and its #interrupt-cells (1 to 4) cells. From
  // `interrupts-extended`, which names a controller for each, or without that property
  // from `interrupts`, for interrupt_parent(n). Behind a nexus it is what the nexus's
  // `interrupt-map` gives for the first cells of `n`'s `reg` (zeros without one). Nothing
  // when there is no such entry, when what it names is not there or gives no cell count,
  // when the map does not have it, or when the map leads to another nexus.
  [[nodiscard]] std::optional<specifier> interrupt(const node& n, std::size_t i) const noexcept;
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
                std::span<const std::uint32_t> irq) const noexcept;
  // The i-th entry of `clocks`: the provider (its phandle) and its #clock-cells (0 to 4).
  [[nodiscard]] std::optional<specifier> clock(const node& n, std::size_t i) const noexcept {
    const auto p = n.find("clocks");
    return p ? reference(*p, "#clock-cells", 0, i) : std::nullopt;
  }
  // The rate of `n`'s i-th clock in Hz, where the tree alone says it: the
  // `clock-frequency` of a provider with one output (no #clock-cells), through dividers
  // and multipliers of a fixed ratio (`fixed-factor-clock`; the result is rounded down)
  // and through what only switches its first clock on and off (`gpio-gate-clock` and
  // `brcm,bcm2835-aux`), at most max_depth providers up. Nothing behind any other
  // provider: the rate is then in the registers of a clock controller (clock(n, i)
  // names it) or with the firmware.
  [[nodiscard]] std::optional<std::uint64_t> clock_rate(const node& n,
                                                        std::size_t i) const noexcept;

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
  static constexpr std::uint32_t no_cells = ~std::uint32_t{0}; // no count, or none readable

  // `count` (at most 4) cells of `p` from cell `at`, all inside it, for `provider`.
  static specifier cells_of(const node& provider, const property& p, std::size_t at,
                            std::uint32_t count) noexcept {
    specifier s{provider, {}, count};
    for (std::uint32_t k = 0; k < count; ++k)
      s.cells[k] = *p.cell(at + k);
    return s;
  }
  // The i-th entry of a list of references: a phandle, then as many cells (at most 4) as
  // the node it names says in `count_name` (`without` if it does not have that property).
  // Phandle 0 is an entry of one cell that names nothing.
  [[nodiscard]] std::optional<specifier> reference(const property& list,
                                                   std::string_view count_name,
                                                   std::uint32_t without,
                                                   std::size_t i) const noexcept;
  // Both forms of dma_address. The form for one byte has its size in the type, so that a
  // program without the other pays nothing for that.
  template <class Size>
  static constexpr bool one_byte = std::is_same_v<Size, std::integral_constant<std::uint64_t, 1>>;
  template <class Size>
  [[nodiscard]] std::optional<std::uint64_t> dma_window(const node& n, std::uint64_t phys,
                                                        Size size) const noexcept {
    std::array<node, max_depth> line;
    const std::size_t k = lineage(n, line);
    std::uint64_t at = phys;
    for (std::size_t b = 0; b + 1 < k; ++b) {
      const auto p = line[b].find("dma-ranges");
      if (!p || p->value.empty())
        continue;
      bool hit = false;
      for (std::size_t e = 0;; ++e) {
        const auto w = line[b].dma_range(e);
        if (!w)
          break;
        if (at >= w->parent && at - w->parent < w->size &&
            (one_byte<Size> || size <= w->size - (at - w->parent))) {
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
    const std::size_t length = st.size();
    const std::string_view strs(reinterpret_cast<const char*>(b_.strings.data()),
                                b_.strings.size());
    std::size_t off = 0;
    unsigned depth = 0;
    bool seen_root = false;
    for (;;) {
      if (off + 4 > length)
        return std::unexpected(error::bad_token);
      const std::uint32_t kind = be32(st.data() + off);
      if (kind == detail::begin_node) {
        if (depth == 0 && seen_root)
          return std::unexpected(error::bad_token); // a second root
        const std::string_view rest(reinterpret_cast<const char*>(st.data() + off + 4),
                                    length - off - 4);
        const auto z = rest.find('\0');
        if (z == std::string_view::npos)
          return std::unexpected(error::bad_name);
        const std::size_t next = off + 4 + pad4(z + 1);
        if (next > length)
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
        if (depth == 0 || off + 12 > length)
          return std::unexpected(error::bad_token);
        const std::uint32_t len = be32(st.data() + off + 4), nameoff = be32(st.data() + off + 8);
        if (!detail::value_fits(len, length - off - 12))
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
  const std::byte* start_ = nullptr; // the header
  std::uint32_t reserved_at_ = 0;    // the reservation block, in bytes from start_
  std::uint32_t reserved_ = 0;       // its entries, the terminator excluded
  node root_;
};

} // namespace vtr::devicetree

#include <vtr/devicetree/board.hpp>                  // IWYU pragma: export
#include <vtr/devicetree/detail/board_impl.hpp>      // IWYU pragma: export
#include <vtr/devicetree/detail/references_impl.hpp> // IWYU pragma: export
#include <vtr/devicetree/node_range.hpp>             // IWYU pragma: export
