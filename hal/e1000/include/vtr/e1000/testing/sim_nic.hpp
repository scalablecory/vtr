// Register models of the 82574L (e1000e_chip) and 82576 (igb_chip), for the driver's tests and a
// program's own. Not for images. Written from Intel's datasheets: the registers the driver uses as
// a regs::sim_space (an undeclared offset, a wrong width, a read of a write-only or a write of a
// read-only register is a recorded fault), with their side effects in hooks:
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
  // A lease that is mapped now.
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

  static dma_addr address_of(const void* memory) noexcept;
  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, direction dir) noexcept;
  void unmap(const lease& buffer, direction dir) noexcept;
  std::expected<dma_addr, machine::dma_error>
  map_static(std::span<const std::byte> memory) noexcept;
  // Ends exactly a mapping map_static made: another span (a shorter one) is a mismatch.
  void unmap_static(std::span<const std::byte> memory) noexcept;
  // Whether the `size` bytes at `at` lie in one mapping that the device may access in this
  // direction.
  bool covers(const std::byte* at, std::size_t size, direction dir) const noexcept;
};
static_assert(machine::dma_domain<host_dma>);

// The simulated card with the registers of `Chip` (above): the driver gets its bus(), and the
// test plays the wire.
template <class Chip>
class sim_nic {
public:
  static constexpr bool igb = std::is_same_v<Chip, igb_chip>;
  using space = regs::sim_space<48>;
  // How it is built, and the faults it has.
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

  explicit sim_nic(host_dma& dma, options chosen = options());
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
  bool deliver(std::span<const std::byte> frame);
  // Writes back the descriptor at RDH as completed with `length`, `eop` and error bits
  // `errors` (the chip's own error field) without touching its buffer, and advances RDH:
  // what a device that misbehaves (or a bad frame) gives the driver.
  bool forge_rx(std::uint16_t length, bool eop, std::uint32_t errors);
  // Sets DD in descriptor `index` of either ring, whatever the head: a stray write-back.
  void forge_done(bool rx, std::uint32_t index);
  void set_link(bool up);
  // Processes the transmit ring now (after tx_paused).
  void run_tx() { process_tx(); }

  [[nodiscard]] bool link_up() const noexcept { return lu_; }
  [[nodiscard]] std::uint32_t rx_head() const noexcept { return rdh_; }
  [[nodiscard]] std::uint32_t rx_tail() const noexcept { return reg32(Chip::rdt::offset); }
  [[nodiscard]] std::uint32_t rx_ring_size() const noexcept { return rdlen() / desc_bytes; }
  [[nodiscard]] std::uint32_t free_rx() const noexcept;
  [[nodiscard]] std::uint32_t ims() const noexcept { return ims_; }
  [[nodiscard]] std::uint32_t icr() const noexcept { return icr_; }
  [[nodiscard]] std::uint32_t eims() const noexcept { return eims_; }
  [[nodiscard]] std::uint32_t eicr() const noexcept { return eicr_; }
  [[nodiscard]] std::uint32_t reg32(std::uint32_t off) const noexcept;
  [[nodiscard]] unsigned total_interrupts() const noexcept;

private:
  using slot = typename space::slot;
  static constexpr std::uint32_t e_rxq0 = e1000e_chip::icr_rxq0, e_txq0 = e1000e_chip::icr_txq0,
                                 e_other = e1000e_chip::icr_other;
  static constexpr std::uint32_t ctrl_ext_iame = 1u << 27;
  static constexpr std::uint32_t igb_icr_txdw = 1u << 0, igb_icr_rxdw = 1u << 7;

  static std::uint64_t load64(const std::byte* p);
  static std::uint32_t load32(const std::byte* p);
  static void put32(std::byte* p, std::uint32_t v) { std::memcpy(p, &v, 4); }
  static void put16(std::byte* p, std::uint16_t v) { std::memcpy(p, &v, 2); }

  std::uint32_t rctl() const noexcept { return reg32(reg::rctl::offset); }
  std::uint32_t rdlen() const noexcept { return reg32(Chip::rdlen::offset); }
  std::uint32_t tdlen() const noexcept { return reg32(Chip::tdlen::offset); }
  std::uint64_t rdba() const noexcept;
  std::uint64_t tdba() const noexcept;
  bool rx_queue_enabled() const noexcept;
  bool tx_queue_enabled() const noexcept;
  std::uint32_t rx_bufsize() const noexcept;
  // The descriptor at index i of a ring based at `base`, checked to lie in a static
  // mapping of the driver.
  std::byte* ring(std::uint64_t base, std::uint32_t i);
  bool accepts(std::span<const std::byte> f) const noexcept;
  void write_rx_back(std::byte* d, std::uint16_t len, bool eop, std::uint32_t errors);
  void rx_written();

  void process_tx();

  // --- interrupts ------------------------------------------------------------------------
  void notify(unsigned vec, unsigned limit);
  void e_notify(std::uint32_t raised, std::uint32_t cause, unsigned shift);
  void e_raise(std::uint32_t old);
  void raise_icr(std::uint32_t cause);
  void raise_eicr(std::uint32_t b);
  void set_ims(std::uint32_t v);
  void set_eims(std::uint32_t v);

  // --- link and PHY ----------------------------------------------------------------------
  void update_link();
  void mdic_write(std::uint32_t v);

  // --- registers -------------------------------------------------------------------------
  void reset();

  template <class R>
  void add(typename space::read_hook r = nullptr, typename space::write_hook w = nullptr);
  static sim_nic& self(void* c) noexcept { return *static_cast<sim_nic*>(c); }

  // A tail that moves hands descriptors over: with VTR_BARRIER_TRACE (the tests), a
  // dma_wmb must have run since the last doorbell (decision 0095).
  std::uint64_t last_rdt_ = 0, last_tdt_ = 0;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_;
#endif
  void tail_moved(std::uint64_t& last, std::uint64_t v, const char* what) noexcept;

  void declare();

  host_dma* dma_;
  options o_;
  std::uint32_t icr_ = 0, ims_ = 0, eicr_ = 0, eims_ = 0;
  std::uint32_t rdh_ = 0, tdh_ = 0;
  std::uint16_t phy_[32]{};
  bool lu_ = false, autoneg_done_ = false;
  std::vector<std::byte> frame_;
};

} // namespace vtr::e1000::testing

#include <vtr/e1000/testing/detail/sim_nic_impl.hpp> // IWYU pragma: export
