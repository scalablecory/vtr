// Register models of the 82574L (e1000e_chip) and 82576 (igb_chip) for the driver tests,
// written from Intel's datasheets: the registers the driver uses as a regs::sim_space (an
// undeclared offset, a wrong width, a read of a write-only or a write of a read-only
// register is a recorded fault), with their side effects in hooks:
//  - CTRL.RST resets every register to its default (receive address 0 from the "NVM");
//    STATUS.GIO_MASTER_ENABLE follows CTRL.GIO_MASTER_DISABLE;
//  - MDIC reaches the PHY at address 1 (others answer ERROR); restarting auto-negotiation
//    brings the 82576's link up (its reset takes it down);
//  - the interrupt causes as in MSI-X mode: ICR and IMS (82574L: IVAR routes RxQ0, TxQ0
//    and Other, EIAC clears the cause and its mask when the message is sent unless
//    CTRL_EXT.IAME; 82576: GPIE MSI-X mode, IVAR0 and IVAR_MISC route into EICR, masked by
//    EIMS, cleared by EIAC). A message is sent only for a cause that becomes pending (set
//    and unmasked) and counted per vector in `interrupts`;
//  - the rings: deliver() writes a frame into the buffers at RDH (several descriptors if it
//    is longer than the buffer size, EOP on the last) and writes the descriptors back; a
//    write of TDT sends every descriptor up to it (frames into `sent`) and writes DD back
//    where RS asks; with VTR_BARRIER_TRACE, a tail that moves with no dma_wmb since the
//    last one is a violation. Without a link nothing is sent until it is back;
//  - surprise removal (options::removed): STATUS and CTRL read all ones and the rings stop;
//    the other registers still answer (a real removed function answers every read so).
// Device addresses are host pointers (host_dma). Every DMA the model makes is checked
// against the mappings the driver holds; a rule the driver breaks is recorded in
// `violations` (the tests require none).
#pragma once

#include <cstring>
#include <deque>
#include <map>
#include <span>
#include <type_traits>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/e1000/e1000e.hpp>
#include <vtr/e1000/igb.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::e1000::testing {

// A machine::dma_domain over host memory that keeps the books an IOMMU would: each lease
// mapping is held with its direction and range until the driver unmaps it.
struct host_dma {
  static constexpr bool coherent = true;
  using direction = machine::dma_direction;
  struct entry {
    std::size_t size;
    direction dir;
  };

  long live = 0, live_static = 0;
  long capacity = -1; // lease mappings available (-1: unlimited)
  long refused = 0, mismatched = 0;
  bool refuse_static = false;
  std::uint64_t static_bias = 0; // added to static mappings' addresses (a translating domain)
  std::map<const std::byte*, entry> held;
  std::map<const std::byte*, std::size_t> held_static;

  static dma_addr address_of(const void* p) noexcept {
    return dma_addr{reinterpret_cast<std::uintptr_t>(p)};
  }
  std::expected<dma_addr, machine::dma_error> map(const lease& l, direction d) noexcept {
    if (capacity >= 0 && live >= capacity) {
      ++refused;
      return std::unexpected(machine::dma_error::exhausted);
    }
    const auto r = machine::dma_range(l);
    if (!held.emplace(r.data(), entry{r.size(), d}).second)
      ++mismatched;
    ++live;
    return address_of(r.data());
  }
  void unmap(const lease& l, direction d) noexcept {
    const auto it = held.find(machine::dma_range(l).data());
    if (it == held.end() || it->second.dir != d)
      ++mismatched;
    if (it != held.end())
      held.erase(it);
    --live;
  }
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte> s) noexcept {
    if (refuse_static)
      return std::unexpected(machine::dma_error::unaddressable);
    held_static[s.data()] = s.size();
    ++live_static;
    return dma_addr{address_of(s.data()).value + static_bias};
  }
  // Ends exactly a mapping map_static made: another span (a shorter one) is a mismatch.
  void unmap_static(std::span<const std::byte> s) noexcept {
    const auto it = held_static.find(s.data());
    if (it == held_static.end() || it->second != s.size())
      ++mismatched;
    if (it != held_static.end())
      held_static.erase(it);
    --live_static;
  }
  // Whether [p, p + n) lies in one mapping the device may access in direction d.
  bool covers(const std::byte* p, std::size_t n, direction d) const noexcept {
    auto it = held.upper_bound(p);
    if (it != held.begin()) {
      --it;
      if (p >= it->first && p + n <= it->first + it->second.size &&
          (it->second.dir == d || it->second.dir == direction::both))
        return true;
    }
    auto st = held_static.upper_bound(p);
    if (st != held_static.begin()) {
      --st;
      if (p >= st->first && p + n <= st->first + st->second)
        return true;
    }
    return false;
  }
};
static_assert(machine::dma_domain<host_dma>);

template <class Chip>
class sim_nic {
public:
  static constexpr bool igb = std::is_same_v<Chip, igb_chip>;
  using space = regs::sim_space<48>;
  struct options {
    io::mac_address mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x56}};
    bool mac_valid = true;           // RAH.AV after reset
    bool reset_sticks = false;       // CTRL.RST never clears
    bool master_never_stops = false; // STATUS.GIO_MASTER_ENABLE stays set
    bool mdic_never_ready = false;
    bool phy_error = false;           // every MDIC access answers ERROR
    bool queue_never_enables = false; // 82576: RXDCTL/TXDCTL.ENABLE never reads back
    bool cable = true;
    bool record_tx = true; // keep sent frames in `sent` (the benchmark does not)
    // Surprise removal: STATUS and CTRL read all ones (a PCIe read with no device
    // answering), and the device takes no frame and sends none.
    bool removed = false;
    bool removed_by_reset = false; // it leaves the bus as the next CTRL.RST is written
  };

  explicit sim_nic(host_dma& d, options o = options()) : dma_(&d), o_(o) {
    declare();
    reset();
  }
  sim_nic(const sim_nic&) = delete;
  sim_nic& operator=(const sim_nic&) = delete;

  typename space::bus_type bus() noexcept { return s.bus(); }
  // The behaviour switches, to change after construction (a reset that sticks at shutdown).
  options& opts() noexcept { return o_; }

  space s;
  std::deque<std::vector<std::byte>> sent;
  std::vector<const char*> violations;
  unsigned interrupts[32]{};
  std::uint64_t rx_dropped = 0; // frames the device could not take (disabled, no buffer)
  std::uint64_t resets = 0, autoneg_restarts = 0;
  bool tx_paused = false; // TDT writes are recorded but the ring is not processed

  // --- the wire side ---------------------------------------------------------------------
  // A frame arrives (without FCS). False if the device dropped it.
  bool deliver(std::span<const std::byte> f) {
    if (o_.removed || !(rctl() & bits::rctl_en) || !link_up() || !rx_queue_enabled() ||
        f.size() < 14) {
      ++rx_dropped;
      return false;
    }
    if (!accepts(f)) {
      ++rx_dropped;
      return false;
    }
    const std::uint32_t n = rdlen() / desc_bytes, bsize = rx_bufsize();
    if (n == 0 || bsize == 0) {
      ++rx_dropped;
      return false;
    }
    const std::size_t need = (f.size() + bsize - 1) / bsize;
    if (free_rx() < need) {
      ++rx_dropped;
      return false;
    }
    std::size_t off = 0;
    while (off < f.size()) {
      std::byte* d = ring(rdba(), rdh_);
      if (d == nullptr)
        return false;
      auto* buf = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(load64(d)));
      const std::size_t len = std::min<std::size_t>(bsize, f.size() - off);
      if (!dma_->covers(buf, bsize, machine::dma_direction::from_device)) {
        violations.push_back("receive descriptor names memory not mapped for the device");
        return false;
      }
      std::memcpy(buf, f.data() + off, len);
      off += len;
      write_rx_back(d, static_cast<std::uint16_t>(len), off == f.size(), 0);
      rdh_ = (rdh_ + 1) % n;
    }
    rx_written();
    return true;
  }
  // Writes back the descriptor at RDH as completed with `length`, `eop` and error bits
  // `errors` (the chip's own error field) without touching its buffer, and advances RDH:
  // what a device that misbehaves (or a bad frame) gives the driver.
  bool forge_rx(std::uint16_t length, bool eop, std::uint32_t errors) {
    const std::uint32_t n = rdlen() / desc_bytes;
    if (n == 0 || free_rx() == 0)
      return false;
    write_rx_back(ring(rdba(), rdh_), length, eop, errors);
    rdh_ = (rdh_ + 1) % n;
    rx_written();
    return true;
  }
  // Sets DD in descriptor `i` of either ring, whatever the head: a stray write-back.
  void forge_done(bool rx, std::uint32_t i) {
    std::byte* d = ring(rx ? rdba() : tdba(), i);
    if (d == nullptr)
      return;
    if (rx) {
      // Status and length only: the buffer address the driver wrote stays.
      if constexpr (igb) {
        put32(d + 8, 3u);
        put16(d + 12, 60);
      } else {
        put16(d + 8, 60);
        d[12] = std::byte{3};
      }
    } else
      d[12] |= std::byte{1};
  }
  void set_link(bool up) {
    o_.cable = up;
    update_link();
  }
  // Processes the transmit ring now (after tx_paused).
  void run_tx() { process_tx(); }

  [[nodiscard]] bool link_up() const noexcept { return lu_; }
  [[nodiscard]] std::uint32_t rx_head() const noexcept { return rdh_; }
  [[nodiscard]] std::uint32_t rx_tail() const noexcept { return reg32(Chip::rdt::offset); }
  [[nodiscard]] std::uint32_t rx_ring_size() const noexcept { return rdlen() / desc_bytes; }
  [[nodiscard]] std::uint32_t free_rx() const noexcept {
    const std::uint32_t n = rdlen() / desc_bytes, t = rx_tail();
    return n == 0 ? 0 : (t + n - rdh_) % n;
  }
  [[nodiscard]] std::uint32_t ims() const noexcept { return ims_; }
  [[nodiscard]] std::uint32_t icr() const noexcept { return icr_; }
  [[nodiscard]] std::uint32_t eims() const noexcept { return eims_; }
  [[nodiscard]] std::uint32_t eicr() const noexcept { return eicr_; }
  [[nodiscard]] std::uint32_t reg32(std::uint32_t off) const noexcept {
    return static_cast<std::uint32_t>(s.peek(off));
  }
  [[nodiscard]] unsigned total_interrupts() const noexcept {
    unsigned t = 0;
    for (unsigned v : interrupts)
      t += v;
    return t;
  }

private:
  using slot = typename space::slot;
  static constexpr std::uint32_t e_rxq0 = e1000e_chip::icr_rxq0, e_txq0 = e1000e_chip::icr_txq0,
                                 e_other = e1000e_chip::icr_other;
  static constexpr std::uint32_t ctrl_ext_iame = 1u << 27;
  static constexpr std::uint32_t igb_icr_txdw = 1u << 0, igb_icr_rxdw = 1u << 7;

  static std::uint64_t load64(const std::byte* p) {
    std::uint64_t v;
    std::memcpy(&v, p, 8);
    return v;
  }
  static std::uint32_t load32(const std::byte* p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
  }
  static void put32(std::byte* p, std::uint32_t v) { std::memcpy(p, &v, 4); }
  static void put16(std::byte* p, std::uint16_t v) { std::memcpy(p, &v, 2); }

  std::uint32_t rctl() const noexcept { return reg32(reg::rctl::offset); }
  std::uint32_t rdlen() const noexcept { return reg32(Chip::rdlen::offset); }
  std::uint32_t tdlen() const noexcept { return reg32(Chip::tdlen::offset); }
  std::uint64_t rdba() const noexcept {
    return reg32(Chip::rdbal::offset) | (std::uint64_t{reg32(Chip::rdbah::offset)} << 32);
  }
  std::uint64_t tdba() const noexcept {
    return reg32(Chip::tdbal::offset) | (std::uint64_t{reg32(Chip::tdbah::offset)} << 32);
  }
  bool rx_queue_enabled() const noexcept {
    if constexpr (igb)
      return reg32(Chip::rxdctl::offset) & igb_chip::queue_enable;
    else
      return true;
  }
  bool tx_queue_enabled() const noexcept {
    if constexpr (igb)
      return reg32(Chip::txdctl::offset) & igb_chip::queue_enable;
    else
      return true;
  }
  std::uint32_t rx_bufsize() const noexcept {
    if constexpr (igb) {
      const std::uint32_t srr = reg32(Chip::srrctl::offset);
      if ((srr >> 25 & 7) != 1)
        return 0; // only one-buffer advanced descriptors are modelled
      return (srr & 0x7f) * 1024;
    } else {
      return (rctl() >> 16 & 3) == 0 && !(rctl() & (1u << 25)) ? 2048 : 0;
    }
  }
  // The descriptor at index i of a ring based at `base`, checked to lie in a static
  // mapping of the driver.
  std::byte* ring(std::uint64_t base, std::uint32_t i) {
    auto* p = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(base)) + std::size_t{i} * 16;
    if (!dma_->covers(p, 16, machine::dma_direction::both)) {
      violations.push_back("descriptor ring outside the driver's mapped memory");
      return nullptr;
    }
    return p;
  }
  bool accepts(std::span<const std::byte> f) const noexcept {
    const auto dst0 = std::to_integer<std::uint8_t>(f[0]);
    bool bcast = true;
    for (int i = 0; i < 6; ++i)
      bcast = bcast && f[i] == std::byte{0xff};
    if (bcast)
      return rctl() & bits::rctl_bam;
    if (dst0 & 1)
      return rctl() & bits::rctl_mpe;
    const std::uint32_t ral = reg32(reg::ral0::offset), rah = reg32(reg::rah0::offset);
    if (!(rah & bits::rah_av))
      return false;
    for (int i = 0; i < 6; ++i) {
      const auto b = static_cast<std::uint8_t>(i < 4 ? ral >> (8 * i) : rah >> (8 * (i - 4)));
      if (std::to_integer<std::uint8_t>(f[i]) != b)
        return false;
    }
    return true;
  }
  void write_rx_back(std::byte* d, std::uint16_t len, bool eop, std::uint32_t errors) {
    if constexpr (igb) {
      std::memset(d, 0, 16);
      put32(d + 8, 1u | (eop ? 2u : 0u) | errors);
      put16(d + 12, len);
    } else {
      put16(d + 8, len);
      put16(d + 10, 0);
      d[12] = std::byte{static_cast<std::uint8_t>(1u | (eop ? 2u : 0u))};
      d[13] = std::byte{static_cast<std::uint8_t>(errors)};
    }
  }
  void rx_written() {
    if constexpr (igb) {
      const std::uint32_t e = reg32(Chip::ivar0::offset) & 0xff;
      if (e & igb_chip::ivar_valid)
        raise_eicr(1u << (e & 0x1f));
      raise_icr(igb_icr_rxdw);
    } else {
      raise_icr(e_rxq0);
    }
  }

  void process_tx() {
    if (o_.removed || !lu_ || !(reg32(reg::tctl::offset) & bits::tctl_en) || !tx_queue_enabled())
      return;
    const std::uint32_t n = tdlen() / desc_bytes;
    const std::uint32_t tail = reg32(Chip::tdt::offset);
    if (n == 0)
      return;
    bool any = false;
    while (tdh_ != tail) {
      std::byte* d = ring(tdba(), tdh_);
      if (d == nullptr)
        return;
      auto* buf = reinterpret_cast<const std::byte*>(static_cast<std::uintptr_t>(load64(d)));
      const std::uint32_t w2 = load32(d + 8), w3 = load32(d + 12);
      std::uint16_t len;
      bool eop, rs;
      if constexpr (igb) {
        if (!(w2 & igb_chip::tx_dext) || (w2 >> 20 & 0xf) != 3)
          violations.push_back("transmit descriptor is not an advanced data descriptor");
        len = static_cast<std::uint16_t>(w2);
        eop = w2 & igb_chip::tx_eop;
        rs = w2 & igb_chip::tx_rs;
        if (!(w2 & igb_chip::tx_ifcs))
          violations.push_back("transmit descriptor without IFCS");
        if (eop && frame_.empty() && (w3 >> 14) != len)
          violations.push_back("transmit PAYLEN is not the frame's length");
      } else {
        const auto cmd = static_cast<std::uint8_t>(w2 >> 24);
        if (cmd & (1u << 5))
          violations.push_back("legacy transmit descriptor with DEXT");
        if (!(cmd & 2))
          violations.push_back("transmit descriptor without IFCS");
        len = static_cast<std::uint16_t>(w2);
        eop = cmd & 1;
        rs = cmd & 8;
      }
      if (len == 0)
        violations.push_back("transmit descriptor of length 0");
      else if (!dma_->covers(buf, len, machine::dma_direction::to_device))
        violations.push_back("transmit descriptor names memory not mapped for the device");
      else if (o_.record_tx)
        frame_.insert(frame_.end(), buf, buf + len);
      if (eop && o_.record_tx) {
        sent.push_back(std::move(frame_));
        frame_.clear();
      }
      if (rs)
        d[12] |= std::byte{1}; // DD (legacy status byte; advanced: bit 0 of the last dword)
      tdh_ = (tdh_ + 1) % n;
      any = true;
    }
    if (any) {
      if constexpr (igb)
        raise_icr(igb_icr_txdw);
      else
        raise_icr(e_txq0);
    }
  }

  // --- interrupts ------------------------------------------------------------------------
  void notify(unsigned vec, unsigned limit) {
    if (vec >= limit) {
      violations.push_back("MSI-X vector past the device's table");
      return;
    }
    ++interrupts[vec];
  }
  void e_notify(std::uint32_t raised, std::uint32_t cause, unsigned shift) {
    if (!(raised & cause))
      return;
    const std::uint32_t ent = reg32(e1000e_chip::ivar::offset) >> shift & 0xf;
    if (ent & e1000e_chip::ivar_valid)
      notify(ent & 7, e1000e_chip::msix_vectors);
    const std::uint32_t ac = reg32(e1000e_chip::eiac::offset) & cause;
    icr_ &= ~ac;
    if (!(reg32(reg::ctrl_ext::offset) & ctrl_ext_iame))
      ims_ &= ~ac;
  }
  void e_raise(std::uint32_t old) {
    if (icr_ & bits::icr_lsc)
      icr_ |= e_other;
    const std::uint32_t raised = icr_ & ims_ & ~old;
    e_notify(raised, e_rxq0, 0);
    e_notify(raised, e_txq0, 8);
    e_notify(raised, e_other, 16);
  }
  void raise_icr(std::uint32_t cause) {
    const std::uint32_t old = icr_ & ims_;
    icr_ |= cause;
    if constexpr (igb) {
      if (!(reg32(Chip::gpie::offset) & igb_chip::gpie_msix_mode))
        return;
      if (icr_ & ims_ & ~old) {
        const std::uint32_t e = reg32(Chip::ivar_misc::offset) >> 8 & 0xff;
        if (e & igb_chip::ivar_valid)
          raise_eicr(1u << (e & 0x1f));
      }
    } else {
      e_raise(old);
    }
  }
  void raise_eicr(std::uint32_t b) {
    const std::uint32_t old = eicr_ & eims_;
    eicr_ |= b;
    const std::uint32_t raised = eicr_ & eims_ & ~old;
    for (unsigned v = 0; v < 32; ++v)
      if (raised & (1u << v)) {
        notify(v, igb_chip::msix_vectors);
        eicr_ &= ~(reg32(igb_chip::eiac::offset) & (1u << v));
      }
  }
  void set_ims(std::uint32_t v) {
    const std::uint32_t old = icr_ & ims_;
    ims_ |= v;
    if constexpr (igb) {
      if ((icr_ & ims_ & ~old) && (reg32(Chip::gpie::offset) & igb_chip::gpie_msix_mode)) {
        const std::uint32_t e = reg32(Chip::ivar_misc::offset) >> 8 & 0xff;
        if (e & igb_chip::ivar_valid)
          raise_eicr(1u << (e & 0x1f));
      }
    } else {
      e_raise(old);
    }
  }
  void set_eims(std::uint32_t v) {
    const std::uint32_t old = eicr_ & eims_;
    eims_ |= v;
    const std::uint32_t raised = eicr_ & eims_ & ~old;
    for (unsigned b = 0; b < 32; ++b)
      if (raised & (1u << b)) {
        notify(b, igb_chip::msix_vectors);
        eicr_ &= ~(reg32(igb_chip::eiac::offset) & (1u << b));
      }
  }

  // --- link and PHY ----------------------------------------------------------------------
  void update_link() {
    const bool up = o_.cable && (!igb || autoneg_done_);
    if (up == lu_)
      return;
    lu_ = up;
    raise_icr(bits::icr_lsc);
    process_tx(); // what waited for the link
  }
  void mdic_write(std::uint32_t v) {
    const std::uint32_t phy = v >> bits::mdic_phy_shift & 0x1f,
                        r = v >> bits::mdic_reg_shift & 0x1f;
    const std::uint32_t op = v & (3u << 26);
    if (o_.mdic_never_ready) {
      s.poke(reg::mdic::offset, v & ~bits::mdic_ready);
      return;
    }
    if (phy != bits::phy_address || o_.phy_error ||
        (op != bits::mdic_op_read && op != bits::mdic_op_write)) {
      s.poke(reg::mdic::offset, v | bits::mdic_ready | bits::mdic_error);
      return;
    }
    if (op == bits::mdic_op_read) {
      s.poke(reg::mdic::offset, (v & ~0xffffu) | phy_[r] | bits::mdic_ready);
      return;
    }
    const auto data = static_cast<std::uint16_t>(v);
    phy_[r] = static_cast<std::uint16_t>(data & ~bits::bmcr_anrestart);
    s.poke(reg::mdic::offset, v | bits::mdic_ready);
    if (r == bits::phy_bmcr && (data & bits::bmcr_anrestart) && (data & bits::bmcr_autoen)) {
      ++autoneg_restarts;
      autoneg_done_ = true;
      update_link();
    }
  }

  // --- registers -------------------------------------------------------------------------
  void reset() {
    ++resets;
    icr_ = ims_ = eicr_ = eims_ = 0;
    rdh_ = tdh_ = 0;
    last_rdt_ = last_tdt_ = 0;
    frame_.clear();
    std::memset(phy_, 0, sizeof phy_);
    phy_[bits::phy_bmcr] = bits::bmcr_autoen | (1u << 6) | (1u << 8); // 1000 Mb/s, full duplex
    s.poke(reg::ctrl::offset,
           igb ? (bits::ctrl_fd | bits::ctrl_lrst) : (bits::ctrl_fd | bits::ctrl_slu));
    for (std::uint32_t off : {reg::ctrl_ext::offset, reg::mdic::offset, reg::rctl::offset,
                              reg::tctl::offset, reg::tipg::offset})
      s.poke(off, 0);
    for (std::uint32_t off :
         {Chip::rdbal::offset, Chip::rdbah::offset, Chip::rdlen::offset, Chip::rdt::offset,
          Chip::tdbal::offset, Chip::tdbah::offset, Chip::tdlen::offset, Chip::tdt::offset})
      s.poke(off, 0);
    if constexpr (igb) {
      for (std::uint32_t off : {Chip::srrctl::offset, Chip::gpie::offset, Chip::eiac::offset,
                                Chip::ivar0::offset, Chip::ivar_misc::offset})
        s.poke(off, 0);
      s.poke(Chip::rxdctl::offset, igb_chip::queue_enable | (1u << 16)); // queue 0 enabled
      s.poke(Chip::txdctl::offset, igb_chip::queue_enable);
      autoneg_done_ = false;
    } else {
      s.poke(Chip::eiac::offset, 0);
      s.poke(Chip::ivar::offset, 0);
    }
    std::uint32_t ral = 0, rah = o_.mac_valid ? bits::rah_av : 0;
    for (int i = 0; i < 4; ++i)
      ral |= std::uint32_t{o_.mac.bytes[i]} << (8 * i);
    rah |= o_.mac.bytes[4] | (std::uint32_t{o_.mac.bytes[5]} << 8);
    s.poke(reg::ral0::offset, ral);
    s.poke(reg::rah0::offset, rah);
    lu_ = o_.cable && !igb;
  }

  template <class R>
  void add(typename space::read_hook r = nullptr, typename space::write_hook w = nullptr) {
    s.template add<R>(0, r, w, this);
  }
  static sim_nic& self(void* c) noexcept { return *static_cast<sim_nic*>(c); }

  // A tail that moves hands descriptors over: with VTR_BARRIER_TRACE (the tests), a
  // dma_wmb must have run since the last doorbell (decision 0095).
  std::uint64_t last_rdt_ = 0, last_tdt_ = 0;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_;
#endif
  void tail_moved(std::uint64_t& last, std::uint64_t v, const char* what) noexcept {
#if defined(VTR_BARRIER_TRACE)
    if (v != last && !ordering_.ordered())
      violations.push_back(what);
#else
    (void)what;
#endif
    last = v;
  }

  void declare() {
    add<reg::ctrl>(
        [](void* c, slot& sl) noexcept -> std::uint64_t {
          return self(c).o_.removed ? 0xffffffffu : sl.value;
        },
        [](void* c, slot& sl, std::uint64_t v) noexcept {
          auto& m = self(c);
          if (m.o_.removed || !(v & bits::ctrl_rst))
            return;
          m.reset();
          if (m.o_.reset_sticks)
            sl.value |= bits::ctrl_rst;
          m.o_.removed = m.o_.removed_by_reset;
        });
    add<reg::status>([](void* c, slot&) noexcept -> std::uint64_t {
      auto& m = self(c);
      if (m.o_.removed)
        return 0xffffffffu;
      std::uint32_t v = bits::status_lu * m.lu_;
      if (m.o_.master_never_stops || !(m.reg32(reg::ctrl::offset) & bits::ctrl_gio_master_disable))
        v |= bits::status_gio_master_enable;
      return v;
    });
    add<reg::ctrl_ext>();
    add<reg::mdic>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
      self(c).mdic_write(static_cast<std::uint32_t>(v));
    });
    add<reg::icr>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).icr_; },
                  [](void* c, slot&, std::uint64_t v) noexcept {
                    self(c).icr_ &= ~static_cast<std::uint32_t>(v);
                  });
    add<reg::ims>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).ims_; },
                  [](void* c, slot&, std::uint64_t v) noexcept {
                    self(c).set_ims(static_cast<std::uint32_t>(v));
                  });
    add<reg::imc>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
      self(c).ims_ &= ~static_cast<std::uint32_t>(v);
    });
    add<reg::rctl>();
    add<reg::tctl>(nullptr, [](void* c, slot&, std::uint64_t) noexcept {
      auto& m = self(c);
      if (!m.tx_paused)
        m.process_tx();
    });
    add<reg::tipg>();
    add<reg::ral0>();
    add<reg::rah0>();
    // Ring registers: base and length may change only while the queue is stopped.
    const auto ring_reg = [](void* c, slot&, std::uint64_t) noexcept {
      auto& m = self(c);
      if ((m.rctl() & bits::rctl_en) && m.rx_queue_enabled())
        m.violations.push_back("receive ring changed while enabled");
    };
    const auto tx_ring_reg = [](void* c, slot&, std::uint64_t) noexcept {
      auto& m = self(c);
      if ((m.reg32(reg::tctl::offset) & bits::tctl_en) && m.tx_queue_enabled())
        m.violations.push_back("transmit ring changed while enabled");
    };
    add<typename Chip::rdbal>(nullptr, ring_reg);
    add<typename Chip::rdbah>(nullptr, ring_reg);
    add<typename Chip::rdlen>(nullptr, [](void* c, slot& sl, std::uint64_t v) noexcept {
      auto& m = self(c);
      if ((m.rctl() & bits::rctl_en) && m.rx_queue_enabled())
        m.violations.push_back("receive ring changed while enabled");
      if (v % 128 != 0 || v == 0)
        m.violations.push_back("RDLEN is not a non-zero multiple of 128");
      (void)sl;
    });
    add<typename Chip::rdh>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).rdh_; },
                            [](void* c, slot&, std::uint64_t v) noexcept {
                              auto& m = self(c);
                              if ((m.rctl() & bits::rctl_en) && m.rx_queue_enabled())
                                m.violations.push_back("RDH written while receive is enabled");
                              m.rdh_ = static_cast<std::uint32_t>(v);
                            });
    add<typename Chip::rdt>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
      auto& m = self(c);
      const std::uint32_t n = m.rdlen() / desc_bytes;
      if (n != 0 && v >= n)
        m.violations.push_back("RDT past the ring");
      m.tail_moved(m.last_rdt_, v, "RDT moved with no dma_wmb since the last doorbell");
    });
    add<typename Chip::tdbal>(nullptr, tx_ring_reg);
    add<typename Chip::tdbah>(nullptr, tx_ring_reg);
    add<typename Chip::tdlen>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
      auto& m = self(c);
      if ((m.reg32(reg::tctl::offset) & bits::tctl_en) && m.tx_queue_enabled())
        m.violations.push_back("transmit ring changed while enabled");
      if (v % 128 != 0 || v == 0)
        m.violations.push_back("TDLEN is not a non-zero multiple of 128");
    });
    add<typename Chip::tdh>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).tdh_; },
                            [](void* c, slot&, std::uint64_t v) noexcept {
                              auto& m = self(c);
                              if ((m.reg32(reg::tctl::offset) & bits::tctl_en) &&
                                  m.tx_queue_enabled())
                                m.violations.push_back("TDH written while transmit is enabled");
                              m.tdh_ = static_cast<std::uint32_t>(v);
                            });
    add<typename Chip::tdt>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
      auto& m = self(c);
      const std::uint32_t n = m.tdlen() / desc_bytes;
      if (n != 0 && v >= n)
        m.violations.push_back("TDT past the ring");
      m.tail_moved(m.last_tdt_, v, "TDT moved with no dma_wmb since the last doorbell");
      if (!m.tx_paused)
        m.process_tx();
    });
    if constexpr (igb) {
      add<typename Chip::srrctl>();
      const auto qctl = [](void* c, slot& sl, std::uint64_t v) noexcept {
        if (self(c).o_.queue_never_enables)
          sl.value = v & ~std::uint64_t{igb_chip::queue_enable};
      };
      add<typename Chip::rxdctl>(nullptr, qctl);
      add<typename Chip::txdctl>(nullptr, qctl);
      add<typename Chip::gpie>();
      add<typename Chip::eims>(
          [](void* c, slot&) noexcept -> std::uint64_t { return self(c).eims_; },
          [](void* c, slot&, std::uint64_t v) noexcept {
            self(c).set_eims(static_cast<std::uint32_t>(v));
          });
      add<typename Chip::eimc>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
        self(c).eims_ &= ~static_cast<std::uint32_t>(v);
      });
      add<typename Chip::eiac>();
      add<typename Chip::eicr>(
          [](void* c, slot&) noexcept -> std::uint64_t { return self(c).eicr_; },
          [](void* c, slot&, std::uint64_t v) noexcept {
            self(c).eicr_ &= ~static_cast<std::uint32_t>(v);
          });
      add<typename Chip::ivar0>();
      add<typename Chip::ivar_misc>();
    } else {
      add<typename Chip::eiac>();
      add<typename Chip::ivar>();
    }
  }

  host_dma* dma_;
  options o_;
  std::uint32_t icr_ = 0, ims_ = 0, eicr_ = 0, eims_ = 0;
  std::uint32_t rdh_ = 0, tdh_ = 0;
  std::uint16_t phy_[32]{};
  bool lu_ = false, autoneg_done_ = false;
  std::vector<std::byte> frame_;
};

} // namespace vtr::e1000::testing
