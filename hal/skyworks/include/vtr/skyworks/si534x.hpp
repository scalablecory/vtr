// The Skyworks (formerly Silicon Labs) Si5340/Si5341 clock generator on I2C (Si5341/40 Rev
// D data sheet Rev. 1.1 and Family Reference Manual Rev. 1.3, "RM" below). Registers are
// 16-bit addresses in 256-byte pages: the page register is 0x01 on every page, and an I2C
// access carries the low byte only (RM 8, 14.1). The driver writes the page only when it
// changes, and forgets it after any error.
//
// Bring-up, in the order the device needs (each a public step, or all through bring_up):
//   wait_ready      DEVICE_READY (0x00FE) polled until 0x0F, bounded (tRDY 15 ms); no
//                   other register, not even PAGE, is touched before (RM 3.x warning)
//   select_io_3v3   IO_VDD_SEL (0x0943[0]) = 1: the first configuration write, for a 3.3 V
//                   host (RM 8, Table 8.1); the page write that reaches it comes first
//   identify        PN_BASE (0x0002, 0x0003), GRADE, DEVICE_REV: wrong_id if not the part
//   preamble        RM 7.2: 0x0B24 = 0xC0 (0xD8 before DEVICE_REV 2), 0x0B25 = 0x00,
//                   0x0502 = 0x01, 0x0505 = 0x03, 0x0957 = 0x17, 0x0B4E = 0x1A; then the
//                   caller (or bring_up, through the delay) waits 300 ms
//   write_registers the register list (a ClockBuilder Pro export without its preamble and
//                   postamble), in bursts of consecutive addresses within a page; checked
//                   whole before the first write
//   postamble       SOFT_RST (0x001C[0]) = 1, then 0x0B24 = 0xC3 (0xDB), 0x0B25 = 0x02
//   wait_lock       status (0x000C) until SYSINCAL and LOL clear, bounded
//
// Frequency steps (RM 6.1.2): writing an N divider's numerator Nx_NUM (44 bits) and then
// its update bit Nx_UPDATE changes the output frequency without a glitch, the phase
// continuous. The driver writes the six numerator bytes in one burst and the update bit
// only after that burst succeeded, so a torn numerator is never made active. `dco` keeps a
// divider's nominal numerator and sets a fractional frequency offset as a new numerator:
// f = Fvco Nx_DEN / (Rx Nx_NUM), so an offset y needs NUM' = NUM / (1 + y). A timed offset
// moves the output's phase continuously; when to apply and remove it is the caller's.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vtr/serial_bus/serial_bus.hpp>

namespace vtr::skyworks::si534x {

namespace sb = vtr::serial_bus;

// 1110 1 A1 A0 (RM Figure 8.3): 0x74 with A1 = A0 = 0, as on the HAT.
inline constexpr std::uint8_t i2c_address(unsigned a1, unsigned a0) noexcept {
  return static_cast<std::uint8_t>(0x74 | (a1 & 1u) << 1 | (a0 & 1u));
}

namespace reg {
inline constexpr std::uint8_t page = 0x01;         // on every page
inline constexpr std::uint8_t device_ready = 0xFE; // on every page
inline constexpr std::uint16_t pn_base = 0x0002;   // 2 bytes, one BCD digit per nibble
inline constexpr std::uint16_t grade = 0x0004;
inline constexpr std::uint16_t device_rev = 0x0005;
inline constexpr std::uint16_t status = 0x000C;
inline constexpr std::uint16_t los_in = 0x000D;
inline constexpr std::uint16_t status_sticky = 0x0011;
inline constexpr std::uint16_t los_in_sticky = 0x0012;
inline constexpr std::uint16_t soft_rst = 0x001C;
inline constexpr std::uint16_t hard_rst = 0x001E;
inline constexpr std::uint16_t outall_disable_low = 0x0102;
inline constexpr std::uint16_t n_update_all = 0x0338;
inline constexpr std::uint16_t io_vdd_sel = 0x0943;
inline constexpr std::uint16_t n_pibyp = 0x0A04;
inline constexpr std::uint16_t preamble_a = 0x0B24;
inline constexpr std::uint16_t preamble_b = 0x0B25;
// N divider n (0 to 3 on the Si5340): NUM at 0x0302 + 11n (6 bytes, 44 bits, least
// significant first), DEN right after it (4 bytes), the update bit at 0x030C + 11n (RM
// Tables 14.160 to 14.166).
constexpr std::uint16_t n_num(unsigned n) noexcept {
  return static_cast<std::uint16_t>(0x0302 + 11 * n);
}
constexpr std::uint16_t n_den(unsigned n) noexcept {
  return static_cast<std::uint16_t>(0x0308 + 11 * n);
}
constexpr std::uint16_t n_update(unsigned n) noexcept {
  return static_cast<std::uint16_t>(0x030C + 11 * n);
}
} // namespace reg

namespace status_bit {
inline constexpr std::uint8_t sysincal = 1u << 0;
inline constexpr std::uint8_t losxaxb = 1u << 1;
inline constexpr std::uint8_t losref = 1u << 2;
inline constexpr std::uint8_t lol = 1u << 3;
inline constexpr std::uint8_t smb_timeout = 1u << 5;
} // namespace status_bit

inline constexpr std::uint8_t ready_value = 0x0F;
inline constexpr unsigned n_dividers = 4; // Si5340: N0 to N3
inline constexpr std::uint64_t num_max = (std::uint64_t{1} << 44) - 1;

struct reg_write {
  std::uint16_t address = 0;
  std::uint8_t value = 0;
};

struct identity {
  std::uint16_t part = 0;    // 0x5340 for an Si5340
  std::uint8_t grade = 0;    // 0 = A, 1 = B, 2 = C, 3 = D
  std::uint8_t revision = 0; // DEVICE_REV
  // Grades A and B have fractional output dividers (DCO); C and D are integer only.
  [[nodiscard]] constexpr bool fractional() const noexcept { return grade <= 1; }
  [[nodiscard]] constexpr bool new_preamble() const noexcept { return revision >= 2; }
};

struct status {
  std::uint8_t flags = 0;  // 0x000C: status_bit
  std::uint8_t los = 0;    // 0x000D: LOS per input [FB_IN IN2 IN1 IN0]
  std::uint8_t sticky = 0; // 0x0011: the same bits, latched until cleared
  std::uint8_t los_sticky = 0;
  [[nodiscard]] constexpr bool locked() const noexcept {
    return (flags & (status_bit::sysincal | status_bit::lol)) == 0;
  }
};

struct n_divider {
  std::uint64_t num = 0; // 44 bits
  std::uint32_t den = 0;
};

struct timing {
  std::uint32_t poll_us = 1'000;
  std::uint32_t ready_max_us = 20'000;      // tRDY: 15 ms after POR (data sheet Table 5.x)
  std::uint32_t preamble_wait_us = 300'000; // RM 7.1 step 2
  std::uint32_t lock_max_us = 500'000;      // tSTART 45 ms plus tACQ 150 ms, with margin
};

struct options {
  std::uint16_t part = 0x5340;
  bool io_3v3 = true; // the host's I/O is 3.3 V: IO_VDD_SEL is set and kept set
};

// Why a register list cannot be loaded as is: the registers bring-up writes itself, or a
// list that would clear IO_VDD_SEL on a 3.3 V host.
constexpr bool list_writable(std::span<const reg_write> list, const options& o) noexcept {
  for (const reg_write& w : list) {
    const auto lo = static_cast<std::uint8_t>(w.address);
    if (lo == reg::page || lo == reg::device_ready || w.address == reg::soft_rst ||
        w.address == reg::hard_rst || w.address == reg::preamble_a || w.address == reg::preamble_b)
      return false;
    if (o.io_3v3 && w.address == reg::io_vdd_sel && (w.value & 1u) == 0)
      return false;
  }
  return true;
}

template <sb::i2c_endpoint I2c, sb::delay Delay>
class synth {
public:
  constexpr synth(I2c& bus, Delay& delay, options o = {}, timing t = {}) noexcept
      : bus_(&bus), delay_(&delay), o_(o), t_(t) {
    if (t_.poll_us == 0)
      t_.poll_us = 1;
  }

  // --- bring-up ---------------------------------------------------------------------

  // DEVICE_READY (0xFE, readable on every page, so no page write) until 0x0F.
  sb::result<void> wait_ready() noexcept {
    const std::uint32_t polls = t_.ready_max_us / t_.poll_us + 2;
    for (std::uint32_t i = 0; i < polls; ++i) {
      std::array<std::uint8_t, 1> v{};
      if (auto r = xfer(std::array<std::uint8_t, 1>{reg::device_ready}, v); !r)
        return r;
      if (v[0] == ready_value) {
        state_ = state::ready;
        return {};
      }
      delay_->wait_us(t_.poll_us);
    }
    ++timeouts_;
    return std::unexpected(sb::device_error::not_ready);
  }

  sb::result<void> select_io_3v3() noexcept {
    if (state_ == state::reset)
      return std::unexpected(sb::device_error::sequence);
    const auto v = read8(reg::io_vdd_sel);
    if (!v)
      return std::unexpected(v.error());
    return write8(reg::io_vdd_sel, static_cast<std::uint8_t>(*v | 1u));
  }

  sb::result<identity> identify() noexcept {
    if (state_ == state::reset)
      return std::unexpected(sb::device_error::sequence);
    std::array<std::uint8_t, 4> b{};
    if (auto r = read(reg::pn_base, b); !r)
      return std::unexpected(r.error());
    const identity id{static_cast<std::uint16_t>(b[1] << 8 | b[0]), b[2], b[3]};
    if (id.part != o_.part)
      return std::unexpected(sb::device_error::wrong_id);
    id_ = id;
    identified_ = true;
    return id;
  }

  sb::result<void> preamble() noexcept {
    if (!identified_ || state_ == state::reset)
      return std::unexpected(sb::device_error::sequence);
    const std::uint8_t a = id_.new_preamble() ? 0xC0 : 0xD8;
    const std::array<reg_write, 6> pre{{{reg::preamble_a, a},
                                        {reg::preamble_b, 0x00},
                                        {0x0502, 0x01},
                                        {0x0505, 0x03},
                                        {0x0957, 0x17},
                                        {0x0B4E, 0x1A}}};
    state_ = state::ready; // a failed preamble leaves no list allowed
    if (auto r = write_list(pre); !r)
      return r;
    state_ = state::preamble;
    return {};
  }

  // The register list, after the preamble and its 300 ms. Checked whole first: a list
  // writing PAGE, DEVICE_READY, a reset, the preamble registers, or clearing IO_VDD_SEL on
  // a 3.3 V host is out_of_range and nothing is written.
  sb::result<void> write_registers(std::span<const reg_write> list) noexcept {
    if (state_ != state::preamble)
      return std::unexpected(sb::device_error::sequence);
    if (!list_writable(list, o_))
      return std::unexpected(sb::device_error::out_of_range);
    return write_list(list);
  }

  sb::result<void> postamble() noexcept {
    if (state_ != state::preamble)
      return std::unexpected(sb::device_error::sequence);
    if (auto r = write8(reg::soft_rst, 0x01); !r)
      return r;
    page_known_ = false; // the soft reset's effect on PAGE is not documented
    const std::uint8_t a = id_.new_preamble() ? 0xC3 : 0xDB;
    const std::array<reg_write, 2> post{{{reg::preamble_a, a}, {reg::preamble_b, 0x02}}};
    if (auto r = write_list(post); !r)
      return r;
    state_ = state::loaded;
    return {};
  }

  sb::result<status> read_status() noexcept {
    std::array<std::uint8_t, 2> a{};
    std::array<std::uint8_t, 2> s{};
    if (auto r = read(reg::status, a); !r)
      return std::unexpected(r.error());
    if (auto r = read(reg::status_sticky, s); !r)
      return std::unexpected(r.error());
    return status{a[0], static_cast<std::uint8_t>(a[1] & 0x0F), s[0],
                  static_cast<std::uint8_t>(s[1] & 0x0F)};
  }

  // The sticky flags are cleared by writing 0 (RM Table 14.103).
  sb::result<void> clear_sticky() noexcept {
    const std::array<reg_write, 2> w{{{reg::status_sticky, 0}, {reg::los_in_sticky, 0}}};
    return write_list(w);
  }

  sb::result<void> wait_lock() noexcept {
    const std::uint32_t polls = t_.lock_max_us / t_.poll_us + 2;
    for (std::uint32_t i = 0; i < polls; ++i) {
      const auto s = read_status();
      if (!s)
        return std::unexpected(s.error());
      if (s->locked())
        return {};
      delay_->wait_us(t_.poll_us);
    }
    ++timeouts_;
    return std::unexpected(sb::device_error::not_ready);
  }

  // Everything above in order, the 300 ms through the delay. The outputs stay as the list
  // leaves them; enable_outputs turns them on.
  sb::result<identity> bring_up(std::span<const reg_write> list) noexcept {
    if (!list_writable(list, o_))
      return std::unexpected(sb::device_error::out_of_range);
    if (auto r = wait_ready(); !r)
      return std::unexpected(r.error());
    if (o_.io_3v3)
      if (auto r = select_io_3v3(); !r)
        return std::unexpected(r.error());
    const auto id = identify();
    if (!id)
      return id;
    if (auto r = preamble(); !r)
      return std::unexpected(r.error());
    delay_->wait_us(t_.preamble_wait_us);
    if (auto r = write_registers(list); !r)
      return std::unexpected(r.error());
    if (auto r = postamble(); !r)
      return std::unexpected(r.error());
    if (auto r = wait_lock(); !r)
      return std::unexpected(r.error());
    if (auto r = clear_sticky(); !r)
      return std::unexpected(r.error());
    return id;
  }

  // OUTALL_DISABLE_LOW (0x0102[0]): 0 disables every output driver.
  sb::result<void> enable_outputs(bool on) noexcept {
    const auto v = read8(reg::outall_disable_low);
    if (!v)
      return std::unexpected(v.error());
    return write8(reg::outall_disable_low, static_cast<std::uint8_t>((*v & ~1u) | (on ? 1u : 0u)));
  }

  // --- N dividers -------------------------------------------------------------------

  sb::result<n_divider> read_divider(unsigned n) noexcept {
    if (n >= n_dividers)
      return std::unexpected(sb::device_error::out_of_range);
    std::array<std::uint8_t, 10> b{};
    if (auto r = read(reg::n_num(n), b); !r)
      return std::unexpected(r.error());
    n_divider d;
    for (int i = 5; i >= 0; --i)
      d.num = d.num << 8 | b[static_cast<std::size_t>(i)];
    for (int i = 9; i >= 6; --i)
      d.den = d.den << 8 | b[static_cast<std::size_t>(i)];
    if (d.num > num_max)
      return std::unexpected(sb::device_error::bad_value);
    return d;
  }

  // Whether divider n can be a DCO: a fractional grade and its phase interpolator not
  // bypassed (N_PIBYP, 0x0A04, must be 0 for a fractional divider: RM 6.1).
  sb::result<void> check_dco(unsigned n) noexcept {
    if (n >= n_dividers)
      return std::unexpected(sb::device_error::out_of_range);
    if (!identified_)
      return std::unexpected(sb::device_error::sequence);
    if (!id_.fractional())
      return std::unexpected(sb::device_error::unsupported);
    const auto v = read8(reg::n_pibyp);
    if (!v)
      return std::unexpected(v.error());
    if ((*v >> n & 1u) != 0)
      return std::unexpected(sb::device_error::unsupported);
    return {};
  }

  // A new numerator for divider n, made active at once and without a glitch: the six NUM
  // bytes in one burst, then Nx_UPDATE, only if the burst succeeded.
  sb::result<void> write_numerator(unsigned n, std::uint64_t num) noexcept {
    if (n >= n_dividers || num == 0 || num > num_max)
      return std::unexpected(sb::device_error::out_of_range);
    std::array<std::uint8_t, 7> w{};
    const std::uint16_t a = reg::n_num(n);
    if (auto r = set_page(static_cast<std::uint8_t>(a >> 8)); !r)
      return r;
    w[0] = static_cast<std::uint8_t>(a);
    for (std::size_t i = 0; i < 6; ++i)
      w[1 + i] = static_cast<std::uint8_t>(num >> (8 * i));
    if (auto r = xfer(w, {}); !r) {
      ++torn_;
      return r;
    }
    return write8(reg::n_update(n), 0x01);
  }

  [[nodiscard]] constexpr const identity& id() const noexcept { return id_; }
  [[nodiscard]] constexpr bool loaded() const noexcept { return state_ == state::loaded; }
  [[nodiscard]] constexpr std::uint64_t timeouts() const noexcept { return timeouts_; }
  // Numerator writes that failed before their update bit (the update was not written).
  [[nodiscard]] constexpr std::uint64_t torn_writes() const noexcept { return torn_; }

  sb::result<std::uint8_t> read8(std::uint16_t address) noexcept {
    std::array<std::uint8_t, 1> b{};
    if (auto r = read(address, b); !r)
      return std::unexpected(r.error());
    return b[0];
  }
  sb::result<void> write8(std::uint16_t address, std::uint8_t v) noexcept {
    const std::array<reg_write, 1> w{{{address, v}}};
    return write_list(w);
  }

private:
  enum class state : std::uint8_t { reset, ready, preamble, loaded };
  static constexpr std::size_t max_burst = 32;

  sb::result<void> xfer(std::span<const std::uint8_t> w, std::span<std::uint8_t> r) noexcept {
    // A read is two transactions (RM Figure 8.5: the address written and stopped, then
    // read); a write is one.
    sb::bus_result<void> x = bus_->write(w);
    if (x && !r.empty())
      x = bus_->read(r);
    if (!x) {
      page_known_ = false;
      return std::unexpected(sb::to_device_error(x.error()));
    }
    return {};
  }
  sb::result<void> set_page(std::uint8_t p) noexcept {
    if (page_known_ && page_ == p)
      return {};
    if (auto r = xfer(std::array<std::uint8_t, 2>{reg::page, p}, {}); !r)
      return r;
    page_ = p;
    page_known_ = true;
    return {};
  }
  // Reads b.size() bytes from `address` on, within its page.
  sb::result<void> read(std::uint16_t address, std::span<std::uint8_t> b) noexcept {
    if (auto r = set_page(static_cast<std::uint8_t>(address >> 8)); !r)
      return r;
    return xfer(std::array<std::uint8_t, 1>{static_cast<std::uint8_t>(address)}, b);
  }
  // Writes in bursts: a run of consecutive addresses on one page, at most max_burst bytes
  // (auto-increment wraps within a page at 0xFF, RM 8.2, so a run never crosses one).
  sb::result<void> write_list(std::span<const reg_write> list) noexcept {
    std::array<std::uint8_t, 1 + max_burst> w{};
    std::size_t i = 0;
    while (i < list.size()) {
      const std::uint16_t a = list[i].address;
      if (auto r = set_page(static_cast<std::uint8_t>(a >> 8)); !r)
        return r;
      w[0] = static_cast<std::uint8_t>(a);
      std::size_t n = 0;
      while (i + n < list.size() && n < max_burst && list[i + n].address == a + n &&
             (a & 0xFF) + n <= 0xFF) {
        w[1 + n] = list[i + n].value;
        ++n;
      }
      if (auto r = xfer(std::span<const std::uint8_t>(w.data(), 1 + n), {}); !r)
        return r;
      i += n;
    }
    return {};
  }

  I2c* bus_;
  Delay* delay_;
  options o_;
  timing t_;
  identity id_{};
  bool identified_ = false;
  state state_ = state::reset;
  std::uint8_t page_ = 0;
  bool page_known_ = false;
  std::uint64_t timeouts_ = 0, torn_ = 0;
};

// A fractional output divider used as a DCO: offsets from its nominal numerator.
template <class Synth>
class dco {
public:
  // Reads divider n's numerator and denominator as the nominal; refuses a divider that
  // cannot be fractional. `max_offset` bounds every offset set (|y| at most it).
  static sb::result<dco> open(Synth& s, unsigned n, double max_offset) noexcept {
    if (!(max_offset > 0 && max_offset < 1e-3))
      return std::unexpected(sb::device_error::out_of_range);
    if (auto r = s.check_dco(n); !r)
      return std::unexpected(r.error());
    const auto d = s.read_divider(n);
    if (!d)
      return std::unexpected(d.error());
    if (d->den == 0 || d->num < std::uint64_t{10} * d->den || d->num > std::uint64_t{4095} * d->den)
      return std::unexpected(sb::device_error::bad_value);
    return dco(s, n, *d, max_offset);
  }

  // Sets the output to nominal x (1 + y), as near as the numerator's step allows; returns
  // the offset applied (nominal / numerator - 1). On an error the output may hold either
  // numerator: known() is false until a later call succeeds.
  sb::result<double> set_offset(double y) noexcept {
    if (!(y >= -max_ && y <= max_))
      return std::unexpected(sb::device_error::out_of_range);
    const double delta = static_cast<double>(nominal_.num) * y / (1.0 + y);
    const auto dn = static_cast<std::int64_t>(delta < 0 ? delta - 0.5 : delta + 0.5);
    return set_numerator(static_cast<std::uint64_t>(static_cast<std::int64_t>(nominal_.num) - dn));
  }

  sb::result<double> set_numerator(std::uint64_t num) noexcept {
    if (num == 0 || num > num_max)
      return std::unexpected(sb::device_error::out_of_range);
    // The bound, plus the rounding of an offset at the bound to a whole numerator step.
    const double applied = offset_of(num);
    const double limit = max_ + 2.0 / static_cast<double>(num);
    if (!(applied >= -limit && applied <= limit))
      return std::unexpected(sb::device_error::out_of_range);
    known_ = false;
    if (auto r = s_->write_numerator(n_, num); !r)
      return std::unexpected(r.error());
    num_ = num;
    known_ = true;
    return applied;
  }

  [[nodiscard]] constexpr const n_divider& nominal() const noexcept { return nominal_; }
  [[nodiscard]] constexpr std::uint64_t numerator() const noexcept { return num_; }
  [[nodiscard]] constexpr bool known() const noexcept { return known_; }
  [[nodiscard]] constexpr double offset() const noexcept { return offset_of(num_); }
  // The offset of one numerator step at the nominal: about 1 / NUM.
  [[nodiscard]] constexpr double resolution() const noexcept {
    return 1.0 / static_cast<double>(nominal_.num);
  }

private:
  constexpr dco(Synth& s, unsigned n, n_divider d, double max_offset) noexcept
      : s_(&s), n_(n), nominal_(d), num_(d.num), max_(max_offset) {}
  [[nodiscard]] constexpr double offset_of(std::uint64_t num) const noexcept {
    return static_cast<double>(static_cast<std::int64_t>(nominal_.num) -
                               static_cast<std::int64_t>(num)) /
           static_cast<double>(num);
  }

  Synth* s_;
  unsigned n_;
  n_divider nominal_;
  std::uint64_t num_;
  double max_;
  bool known_ = true;
};

} // namespace vtr::skyworks::si534x
