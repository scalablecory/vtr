// Generic Ethernet PHYs over MDIO (IEEE 802.3 clauses 22, 28, 40 and 45): identification,
// reset, auto-negotiation, forced modes, loopback and the link state a MAC needs (up,
// speed, duplex, pause), read from the standard registers alone. A PHY driver is generic
// over its bus (mdio.hpp): it does not know whose MDIO bus it is on.
//
// c22_phy drives a clause 22 PHY (10, 100 and 1000BASE-T copper): basic control and
// status (22.2.4.1, 22.2.4.2), the PHY identifier (22.2.4.3.1), the auto-negotiation
// advertisement and link partner ability (28.2.4.1.3, 28.2.4.1.4), 1000BASE-T control and
// status (40.5.1.1) and extended status (22.2.4.4). The negotiated mode is resolved by the
// priority of Annex 28B.3, pause by table 28B-3.
//
// c45_phy drives a clause 45 PHY: the PMA/PMD and PCS status (45.2.1.2, 45.2.3.2), the
// devices in package (45.2.1.4), the PMA/PMD identifier (45.2.1.3), the auto-negotiation
// MMD's control and status (45.2.7.1, 45.2.7.2) and the speed selection of PMA/PMD
// control 1 (45.2.1.1.3).
//
// Link status bits latch low (22.2.4.2.13, 45.2.1.2.3): status() reads them twice, so it
// reports the link now; link_changed() reads once more while the link was up, so a drop
// since the last call is reported even when the link is back. A PHY has no interrupt here: the
// MAC's driver or the composition polls. Every wait on the PHY is bounded by a count of reads.
//
// A PHY that is gone (unplugged, unpowered, held in reset) reads all ones, which taken for
// register values is the best of links. Every call here except the raw read and write
// answers `absent` instead: a register that reads all ones is believed only if the control
// register, which never does, reads otherwise. A bus held low (all zeros) is `absent` to
// identify(), and no link to status().
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <vtr/phy/mdio.hpp>

namespace vtr::phy {

enum class error : std::uint8_t {
  bus,           // the MDIO bus failed an access (mdio_error)
  absent,        // no PHY answers (all ones, or an identifier of zero), now or any more
  reset_timeout, // the reset bit did not clear within reset_polls reads
  unsupported,   // a mode the PHY does not have (forced 1000 Mb/s, or a speed it lacks)
};

[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::bus:
    return "the management bus did not answer; its clock or its pins may be set up wrong";
  case error::absent:
    return "no PHY answered; it may have no power, be held in reset, or be at another address";
  case error::reset_timeout:
    return "the PHY did not finish its reset";
  case error::unsupported:
    return "the PHY cannot do what was asked of it; compare the speeds with its data sheet";
  }
  return "unknown error";
}

// A reset completes within 0.5 s (22.2.4.1.1); each read is a full MDIO frame (at least
// 64 bit times at 2.5 MHz, about 26 us), so this bound is well past it on any bus.
inline constexpr std::uint32_t reset_polls = 100'000;

// Clause 22 registers and bits (22.2.4).
namespace c22 {
inline constexpr std::uint8_t bmcr = 0, bmsr = 1, id1 = 2, id2 = 3, anar = 4, anlpar = 5, aner = 6,
                              ctrl1000 = 9, stat1000 = 10, estatus = 15;
inline constexpr std::uint16_t bmcr_reset = 1u << 15, bmcr_loopback = 1u << 14,
                               bmcr_speed_lsb = 1u << 13, bmcr_an_enable = 1u << 12,
                               bmcr_power_down = 1u << 11, bmcr_isolate = 1u << 10,
                               bmcr_an_restart = 1u << 9, bmcr_full_duplex = 1u << 8,
                               bmcr_speed_msb = 1u << 6;
inline constexpr std::uint16_t bmsr_100t4 = 1u << 15, bmsr_100x_fd = 1u << 14,
                               bmsr_100x_hd = 1u << 13, bmsr_10_fd = 1u << 12,
                               bmsr_10_hd = 1u << 11, bmsr_estatus = 1u << 8,
                               bmsr_an_complete = 1u << 5, bmsr_an_ability = 1u << 3,
                               bmsr_link = 1u << 2;
// Advertisement and link partner ability (the IEEE 802.3 selector field is 1).
inline constexpr std::uint16_t an_selector_8023 = 0x0001, an_10_hd = 1u << 5, an_10_fd = 1u << 6,
                               an_100tx_hd = 1u << 7, an_100tx_fd = 1u << 8, an_100t4 = 1u << 9,
                               an_pause = 1u << 10, an_asym_pause = 1u << 11, an_abilities = 0x0fe0;
inline constexpr std::uint16_t ctrl1000_hd = 1u << 8, ctrl1000_fd = 1u << 9;
inline constexpr std::uint16_t stat1000_lp_hd = 1u << 10, stat1000_lp_fd = 1u << 11;
inline constexpr std::uint16_t estatus_1000t_hd = 1u << 12, estatus_1000t_fd = 1u << 13;
} // namespace c22

// Clause 45 registers and bits (45.2).
namespace c45 {
inline constexpr std::uint16_t ctrl1 = 0, stat1 = 1, id1 = 2, id2 = 3, devs1 = 5, devs2 = 6;
inline constexpr std::uint16_t ctrl1_reset = 1u << 15, ctrl1_speed_lsb = 1u << 13,
                               ctrl1_speed_msb = 1u << 6, ctrl1_speed_mask = 0xfu << 2,
                               ctrl1_pma_loopback = 1u << 0;
inline constexpr std::uint16_t stat1_link = 1u << 2;
inline constexpr std::uint16_t an_ctrl_enable = 1u << 12, an_ctrl_restart = 1u << 9,
                               an_stat_complete = 1u << 5;
} // namespace c45

struct phy_id {
  std::uint32_t raw = 0;     // register 2 in the high half, register 3 in the low
  std::uint32_t oui = 0;     // bits 3 to 24 of the organizationally unique identifier
  std::uint8_t model = 0;    // the manufacturer's model number (6 bits)
  std::uint8_t revision = 0; // the manufacturer's revision number (4 bits)
  friend bool operator==(const phy_id&, const phy_id&) = default;
};
constexpr phy_id decode_id(std::uint16_t r2, std::uint16_t r3) noexcept {
  return {(std::uint32_t{r2} << 16) | r3, (std::uint32_t{r2} << 6) | (r3 >> 10),
          static_cast<std::uint8_t>((r3 >> 4) & 0x3f), static_cast<std::uint8_t>(r3 & 0xf)};
}
// An identifier no PHY has: the bus pulled up (no PHY) or held low.
constexpr bool id_absent(std::uint16_t r2, std::uint16_t r3) noexcept {
  return (r2 == 0xffff && r3 == 0xffff) || (r2 == 0 && r3 == 0);
}

struct link_status {
  bool up = false;        // the link is up and its mode resolved
  std::uint32_t mbps = 0; // 10, 100, 1000, 2500, 5000, 10000, ...; 0 while down
  bool full_duplex = false;
  bool autoneg = false;  // the mode came from auto-negotiation (not forced)
  bool tx_pause = false; // send PAUSE frames (table 28B-3)
  bool rx_pause = false; // honour received PAUSE frames
  friend bool operator==(const link_status&, const link_status&) = default;
};

// What start_autoneg offers, intersected with what the PHY says it can do.
struct advertisement {
  bool mbps10 = true, mbps100 = true, mbps1000 = true;
  bool half_duplex = true; // the half-duplex modes too
  bool pause = false, asym_pause = false;
};

// Pause resolution, table 28B-3: local and partner PAUSE and ASM_DIR bits.
constexpr void resolve_pause(link_status& s, bool lp, bool la, bool rp, bool ra) noexcept {
  if (lp && rp) {
    s.tx_pause = s.rx_pause = true;
  } else if (!lp && la && rp && ra) {
    s.tx_pause = true;
  } else if (lp && la && !rp && ra) {
    s.rx_pause = true;
  }
}

// The highest common mode of an auto-negotiation (Annex 28B.3): 1000BASE-T full, half,
// 100BASE-TX full, 100BASE-T4, 100BASE-TX half, 10BASE-T full, half. 100BASE-T2 is not
// resolved (no PHY made it). False if the two sides share no mode.
constexpr bool resolve_autoneg(link_status& s, std::uint16_t anar, std::uint16_t anlpar,
                               std::uint16_t ctrl1000, std::uint16_t stat1000) noexcept;

// The speed of clause 45 PMA/PMD control 1 (45.2.1.1.3), 0 for a selection not listed.
constexpr std::uint32_t c45_speed(std::uint16_t ctrl1) noexcept;

namespace detail {
template <class T>
std::expected<T, error> bus_failed() noexcept {
  return std::unexpected(error::bus);
}
inline constexpr std::uint16_t nobody = 0xffff; // what the bus reads when no PHY drives it
} // namespace detail

// The member functions' bodies are in detail/phy_impl.hpp, included at the end.

// A clause 22 PHY at `address` on bus B.
template <mdio_bus B>
class c22_phy {
public:
  c22_phy(B& bus, std::uint8_t address) noexcept : bus_(&bus), addr_(address) {}

  [[nodiscard]] std::uint8_t address() const noexcept { return addr_; }

  // Registers 2 and 3; absent if they read all ones or all zeros.
  std::expected<phy_id, error> identify() noexcept;

  // BMCR.RESET, then a bounded wait for it to clear; the registers are at their defaults
  // after (auto-negotiation enabled on most PHYs). `absent` at once if no PHY answers, and
  // after the wait if it left during it.
  std::expected<void, error> reset() noexcept;

  // Advertises the modes of `a` the PHY has (BMSR, and extended status for 1000BASE-T),
  // and enables and restarts auto-negotiation; unsupported if the PHY cannot negotiate or
  // shares no mode with `a`.
  std::expected<void, error> start_autoneg(const advertisement& a = {}) noexcept;

  // Auto-negotiation off, the mode forced: 10 or 100 Mb/s, either duplex. 1000BASE-T
  // needs auto-negotiation (40.5.1): forcing it is unsupported, as is a mode the PHY's
  // BMSR does not list.
  std::expected<void, error> force(std::uint32_t mbps, bool full_duplex) noexcept;

  // BMCR.LOOPBACK: what the MAC sends comes back to it, nothing reaches the wire.
  std::expected<void, error> set_loopback(bool on) noexcept;

  // The link now: BMSR read twice (its link bit latches low), then the mode, resolved from
  // the advertisements when auto-negotiation is on (up only once it completed and the two
  // sides share a mode), or from BMCR when it is forced. Down while a restart is asked for and
  // has not begun: until then the PHY's registers tell of the link before (22.2.4.1.7).
  std::expected<link_status, error> status() noexcept;

  // The new state if it differs from the last one this returned. While the link was up,
  // BMSR is read once first: a drop latched since the last call is reported as down
  // (and the link's return at the next call), so a flap between two polls is not missed.
  // An error leaves the last state as it is: the caller decides what a PHY that is `absent`
  // does to the link.
  std::expected<std::optional<link_status>, error> link_changed() noexcept;
  [[nodiscard]] const link_status& last() const noexcept { return last_; } // what it last found

  // One register as the bus has it: all ones from a PHY that is not there.
  std::expected<std::uint16_t, error> read(std::uint8_t reg) noexcept;
  std::expected<void, error> write(std::uint8_t reg, std::uint16_t v) noexcept;

private:
  // read(), or `absent` if the PHY is gone (BMCR too reads all ones).
  std::expected<std::uint16_t, error> answered(std::uint8_t reg) noexcept;

  B* bus_;
  std::uint8_t addr_;
  link_status last_{};
};

// The first address from `from` to 31 where a clause 22 PHY answers with an identifier.
template <mdio_bus B>
std::expected<std::uint8_t, error> find_c22(B& bus, std::uint8_t from = 0) noexcept;

struct c45_identity {
  phy_id id;                 // the PMA/PMD's identifier (1.2, 1.3)
  std::uint32_t devices = 0; // devices in package: bit n is MMD n (1.5 low, 1.6 high)
};

// A clause 45 PHY at port address `port` on bus B (a native clause 45 bus, or
// mmd_over_c22).
template <mdio45_bus B>
class c45_phy {
public:
  c45_phy(B& bus, std::uint8_t port) noexcept : bus_(&bus), port_(port) {}

  [[nodiscard]] std::uint8_t port() const noexcept { return port_; }

  // Asks which parts this PHY has, on which status() and restart_autoneg() depend: the first of
  // them does it if the program has not. Call it again if another PHY may have come.
  std::expected<c45_identity, error> identify() noexcept;

  // PMA/PMD control 1 reset, a bounded wait for it to clear.
  std::expected<void, error> reset() noexcept;

  // Auto-negotiation enabled and restarted in the AN MMD; unsupported without one.
  std::expected<void, error> restart_autoneg() noexcept;

  // PMA/PMD control 1 local loopback.
  std::expected<void, error> set_loopback(bool on) noexcept;

  // Up when the PMA/PMD and (if present) the PCS report receive link (each read twice:
  // the bits latch low) and, with auto-negotiation enabled, it completed since the last
  // restart, down while that has not begun (45.2.7.1.5). The speed is
  // PMA/PMD control 1's selection; clause 45 links are taken as full duplex.
  std::expected<link_status, error> status() noexcept;

  // As c22_phy's: while up, the PMA/PMD's latched bit is read once first, so a drop
  // between two calls is reported.
  std::expected<std::optional<link_status>, error> link_changed() noexcept;
  [[nodiscard]] const link_status& last() const noexcept { return last_; } // what it last found

  // A part the PHY has, once identify() or status() has asked it.
  [[nodiscard]] bool has(std::uint8_t devad) const noexcept { return devices_ & (1u << devad); }

  std::expected<std::uint16_t, error> read(std::uint8_t devad, std::uint16_t reg) noexcept;
  std::expected<void, error> write(std::uint8_t devad, std::uint16_t reg, std::uint16_t v) noexcept;

private:
  // read(), or `absent` if the MMD is gone (its control 1 too reads all ones).
  std::expected<std::uint16_t, error> answered(std::uint8_t devad, std::uint16_t reg) noexcept;
  std::expected<bool, error> latched(std::uint8_t devad) noexcept;
  std::expected<void, error> identify_once() noexcept;

  B* bus_;
  std::uint8_t port_;
  std::uint32_t devices_ = 0; // from identify(); 0 before it, as every PHY has a PMA/PMD
  link_status last_{};
};

// The interval between a composition's link polls (seconds): `base` while the PHY
// answers; after a poll that failed on the bus, twice the last interval, at most `cap`;
// back to `base` at the first answer. A stuck MDIO port costs a MAC its bounded wait per
// failed frame (gem_mdio: up to 100,000 status reads, 10 to 20 ms on silicon), so polling
// one every second would spend that every second, forever; backing off bounds it to one
// such wait per `cap` seconds.
struct poll_backoff {
  std::uint32_t base = 1, cap = 64;
  std::uint32_t interval = 1;

  constexpr void answered() noexcept { interval = base; }
  constexpr void failed() noexcept { interval = interval >= cap / 2 ? cap : interval * 2; }
};

} // namespace vtr::phy

#include <vtr/phy/detail/phy_impl.hpp> // IWYU pragma: export
