// Fuzzes enumeration with assignment (pci::assign), the capability walks and the error,
// link and MSI readers over a configuration space a hostile device controls: up to eight
// functions placed anywhere in a tree of bridges (the simulated space routes by the bus
// numbers written, as hardware does), each with its header, capabilities and extended
// capabilities from the input and the write masks that decide how BAR sizing and the
// bridge windows answer. Whatever the registers say, every assignment must stay inside
// the window or aperture above it, aligned, disjoint from its siblings, no bridge forwards
// what would turn on a BAR of its own without an address, and every loop must end. Then each
// bridge is reset, and what is behind it restored from the topology and from what was saved.
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/reset.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>

namespace {
using sim = vtr::pci::testing::sim_config<8>;
sim space;
vtr::pci::topology<8> topo;

// Bytes the input gives each function: parent, device, function, then registers and masks.
constexpr std::size_t header = 3, cfg_bytes = 128, mask_bytes = 64, ext_bytes = 32;
constexpr std::size_t per_function = header + cfg_bytes + mask_bytes + ext_bytes;

constexpr vtr::pci::resources apertures{
    {0, 0x10000}, {0x1000'0000, 0x2eff'0000}, {0x80'0000'0000, 0x80'0000'0000}, 0, 255};

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

vtr::pci::aperture above(std::size_t i, vtr::pci::space k) {
  const auto p = topo[i].parent;
  if (p == vtr::pci::node::none) {
    const vtr::pci::aperture* a[] = {&apertures.io, &apertures.memory, &apertures.prefetchable};
    return *a[static_cast<unsigned>(k)];
  }
  const auto& w = topo[p].window[static_cast<unsigned>(k)];
  return w.assigned ? vtr::pci::aperture{w.base, w.size} : vtr::pci::aperture{};
}

template <class F>
void each_assigned(F&& f) {
  for (std::size_t i = 0; i < topo.size(); ++i) {
    for (const auto& b : topo[i].bar)
      if (b.present() && b.assigned)
        f(i, b);
    for (const auto& w : topo[i].window)
      if (w.present() && w.assigned)
        f(i, w);
  }
}

constexpr vtr::pci::reset_timing timing{1, 10, 100, 50, 50, 5};
// The longest that each of the at most eight levels takes: the link, the settle time and the
// retries.
constexpr std::uint64_t level_us = 100 + 50 + 50 + 3 * 5;
std::uint64_t clock_us() { return space.now; }
void sleep_us(std::uint64_t us) { space.now += us ? us : 1; }

// A reset below bridge i, bounded whatever the devices answer, then restored.
void reset_with_topology(std::size_t i) {
  const vtr::pci::device<sim> bridge(space, topo[i].addr);
  check(vtr::pci::reset_secondary_bus(bridge, clock_us, sleep_us, timing) >=
        vtr::pci::reset_state::done);
  const std::uint64_t start = space.now;
  check(vtr::pci::restore_subtree(space, topo, i, clock_us, sleep_us, timing) <= topo.size() - i);
  check(space.now - start <= 8 * level_us);
  check(topo.restore(space, i) <= topo.size() - i);
}

// The reset that saves for itself is bounded as well, and saving writes nothing. The storage, for
// the port and eight functions, has its exact size on the heap.
void reset_with_saved(const vtr::pci::device<sim>& bridge) {
  const auto places = std::make_unique<vtr::pci::saved_function[]>(9);
  const std::span storage(places.get(), 9);
  const std::uint64_t start = space.now;
  const auto did = vtr::pci::reset_below(bridge, storage, clock_us, sleep_us, timing);
  check(did.state != vtr::pci::reset_state::no_room);
  check(did.functions <= 8 && did.missing <= did.functions);
  check(space.now - start <= 1 + 9 * level_us); // the reset itself is one more
  const unsigned writes = space.writes;
  vtr::pci::saved_functions small(storage.first(2));
  check(small.save(bridge) ? small.size() >= 1 && small.size() <= 2 : small.size() == 0);
  if (const auto port = vtr::pci::port_above(bridge))
    check(port->addr().bus < bridge.addr().bus);
  check(space.writes == writes);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  namespace pci = vtr::pci;
  space.clear();
  const std::size_t functions = size / per_function > 8 ? 8 : size / per_function;
  for (std::size_t i = 0; i < functions; ++i) {
    const std::uint8_t* p = data + i * per_function;
    const std::size_t parent = p[0] % (i + 1) == i ? sim::none : p[0] % (i + 1);
    const std::size_t f = space.add(parent, p[1] & 31, p[2] & 7, 0, 0, 0);
    auto& fn = space.at(f);
    std::memcpy(fn.cfg.data(), p + header, cfg_bytes);
    std::memcpy(fn.wmask.data() + 0x04, p + header + cfg_bytes, mask_bytes); // command..0x43
    std::memcpy(fn.cfg.data() + 0x100, p + header + cfg_bytes + mask_bytes, ext_bytes);
    fn.ready_after_reset = p[header] % 4 * 1000;
    fn.link_after_reset = p[header + 1] % 4 * 1000;
  }
  space.snapshot();
  const auto res = pci::assign(space, apertures, topo);
  check(res.functions <= 8 && res.functions == topo.size());

  // The oracle: inside the window above, aligned, disjoint from siblings of its space.
  each_assigned([&](std::size_t i, const pci::resource& x) {
    const auto a = above(i, x.kind);
    check(x.base >= a.base && x.size <= a.end() - x.base);
    check(x.align && x.base % x.align == 0);
    each_assigned([&](std::size_t j, const pci::resource& y) {
      if (&x != &y && topo[i].parent == topo[j].parent && x.kind == y.kind)
        check(x.base >= y.base + y.size || y.base >= x.base + x.size);
    });
  });

  for (std::size_t i = 0; i < topo.size(); ++i) {
    const auto& n = topo[i];
    // An open window turns on decoding of the bridge's own BARs: none is without address.
    for (const auto& w : n.window)
      for (const auto& b : n.bar)
        check(!w.present() || !w.assigned || !b.present() || b.assigned ||
              (w.kind == pci::space::io) != (b.kind == pci::space::io));
    if (const auto r = topo.intx(i))
      check(r->pin >= 1 && r->pin <= 4);
    pci::device<sim> d(space, n.addr);
    std::uint16_t ext = 0;
    for (int hops = 0; hops < 8 && (ext = d.find_ext_capability(pci::ext_cap::aer, ext)); ++hops)
      check(ext >= 0x100 && ext < 0x1000);
    (void)pci::read_link(d);
    const auto e = pci::read_errors(d);
    pci::clear_errors(d, e);
    pci::msi_info m;
    if (d.read_msi(m))
      (void)d.enable_msi(m, vtr::dma_addr{0x0802'0040}, 64, m.max_log2);
    pci::msix_info x;
    if (d.read_msix(x))
      (void)x.table_fits(d.read_bar(x.table_bar & 7));
    if (n.bridge() && n.secondary) {
      reset_with_topology(i);
      reset_with_saved(d);
    }
  }
  return 0;
}
