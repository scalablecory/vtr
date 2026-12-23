// The bodies of spi_nor::testing::model (vtr/spi_nor/testing/model.hpp, which says what it
// does and from which sources, and includes this file at its end; include that header).
#pragma once

#include <algorithm>
#include <vtr/core/panic.hpp>
#include <vtr/spi_nor/testing/model.hpp>

namespace vtr::spi_nor::testing {

namespace detail {
inline constexpr std::uint32_t ecc_unit = 16;
inline constexpr time::duration reset_time = time::microseconds(30); // tRST [8.2.37]
} // namespace detail

inline model::model(time::clock_ref clock, std::span<std::byte> media,
                    const model_config& config) noexcept
    : clock_(clock), media_(media), config_(config), noise_(config.seed) {
  VTR_ASSERT(media.size() == config.chip.bytes && config.chip.page <= largest_page);
}

// --- the state -------------------------------------------------------------------------------

inline bool model::busy() noexcept {
  if (busy_ && !stuck_ && clock_.now() >= busy_until_)
    finish();
  return busy_;
}

inline void model::finish() noexcept {
  busy_ = false;
  if (!failed_ && !config_.like_qemu) {
    latch_shows_ = latch_ && config_.latch_late;
    latch_ = false;
  }
  failed_ = false;
}

inline void model::unstick() noexcept {
  stuck_ = false;
  busy_until_ = clock_.now();
}

inline void model::be_busy(time::duration length) noexcept {
  busy_ = true;
  latch_ = true;
  under_way_ = {};
  busy_until_ = clock_.now() + length;
}

inline void model::protect(std::uint64_t first, std::uint64_t bytes,
                           std::uint8_t status_bits) noexcept {
  protected_ = {first, bytes};
  protection_ = status_bits;
}

inline void model::set_flags(std::uint8_t status_bits, std::uint8_t flag_bits) noexcept {
  status_flags_ = status_bits;
  flag_flags_ = flag_bits;
}

inline void model::cut_at(unsigned step) noexcept {
  cut_armed_ = true;
  cut_after_ = step;
}

inline void model::reset_state() noexcept {
  latch_ = latch_shows_ = busy_ = failed_ = four_mode_ = powered_down_ = reset_enabled_ = false;
  status_flags_ = flag_flags_ = 0;
}

inline void model::power_on() noexcept {
  reset_state();
  powered_ = true;
  cut_armed_ = false;
}

inline std::uint8_t model::status() noexcept {
  if (config_.like_qemu)
    return static_cast<std::uint8_t>((latch_ ? status_bit::write_enabled : 0) | protection_);
  int value = protection_ | status_flags_;
  if (busy() && config_.busy_in_status)
    value |= status_bit::busy;
  if (latch_ || latch_shows_)
    value |= status_bit::write_enabled;
  return static_cast<std::uint8_t>(value);
}

inline std::uint8_t model::flags() noexcept {
  return static_cast<std::uint8_t>((busy() ? 0 : flag_bit::ready) | flag_flags_);
}

// Leaves in the range what a part-done operation could: noise.
inline void model::damage(range r) noexcept { (void)noise_.fill(media_.subspan(r.first, r.bytes)); }

// --- a transaction ---------------------------------------------------------------------------

inline void model::select(const spi::device_config& /*config*/, std::uint32_t /*hz*/) noexcept {
  count_ = 0;
  address_ = 0;
  kind_ = kind::ignored;
  first_status_ = status();
  first_flags_ = flags();
}

inline void model::decode(std::uint8_t opcode) noexcept {
  opcode_ = opcode;
  ++counts_[opcode];
  kind_ = kind::ignored;
  if (!powered_ || clock_.now() < deaf_until_ || (powered_down_ && opcode != 0xab))
    return;
  const bool flag_register = config_.chip.failures == failure_flags::flag_status;
  if (opcode == opcode::read_status) {
    kind_ = kind::status;
    return;
  }
  if (opcode == opcode::read_flag_status && flag_register) {
    kind_ = kind::flags;
    return;
  }
  if (busy() && opcode != 0x66 && opcode != 0x99) {
    ++mistakes_.while_busy;
    return;
  }

  const std::uint32_t by_mode = four_mode_ ? 4 : 3;
  const auto addressed_as = [this](kind what, std::uint32_t address_bytes, std::uint32_t dummies) {
    kind_ = what;
    address_bytes_ = address_bytes;
    header_ = 1 + address_bytes + dummies;
  };
  switch (opcode) {
  case 0x9f:
    kind_ = kind::id;
    return;
  case 0x5a:
    return addressed_as(kind::sfdp, 3, 1);
  case 0x03:
    return addressed_as(kind::read, by_mode, 0);
  case 0x0b:
    return addressed_as(kind::read, by_mode, 1);
  case 0x13:
    return addressed_as(kind::read, 4, 0);
  case 0x0c:
    return addressed_as(kind::read, 4, 1);
  case 0x02:
    page_.fill(std::byte{0xff});
    return addressed_as(kind::program, by_mode, 0);
  case 0x12:
    page_.fill(std::byte{0xff});
    return addressed_as(kind::program, 4, 0);
  case 0x04:
  case 0x06:
  case 0x66:
  case 0x99:
  case 0xab:
  case 0xb7:
  case 0xb9:
  case 0xe9:
    kind_ = kind::plain;
    return;
  default:
    break;
  }
  if (clear_opcode(config_.chip.failures) == opcode) {
    kind_ = kind::plain;
    return;
  }
  for (const erase_type& type : config_.chip.erases) {
    if (type.bytes == 0 || (opcode != type.opcode && opcode != type.opcode_four))
      continue;
    erase_ = &type;
    return addressed_as(kind::erase, opcode == type.opcode ? by_mode : 4, 0);
  }
  ++mistakes_.unknown;
}

inline std::uint32_t model::exchange(std::uint32_t mosi) noexcept {
  constexpr std::uint32_t nothing = 0xff;
  const std::uint32_t at = count_++;
  if (at == 0) {
    decode(static_cast<std::uint8_t>(mosi));
    return nothing;
  }
  switch (kind_) {
  case kind::ignored:
  case kind::plain:
    return nothing;
  case kind::status:
    if (at == 1) {
      latch_shows_ = latch_shows_ && (first_status_ & status_bit::busy) != 0;
      return first_status_;
    }
    return status();
  case kind::flags:
    return at == 1 ? first_flags_ : flags();
  case kind::id:
    return at == 1 ? config_.id.manufacturer : at <= 3 ? config_.id.type[at - 2] : 0;
  default:
    break;
  }
  if (at <= address_bytes_) {
    address_ = address_ << 8 | mosi;
    return nothing;
  }
  if (at < header_)
    return nothing;
  const std::uint64_t i = at - header_;
  if (kind_ == kind::sfdp) {
    if (config_.sfdp.empty())
      return 0;
    return address_ + i < config_.sfdp.size()
               ? std::to_integer<std::uint32_t>(config_.sfdp[address_ + i])
               : nothing;
  }
  if (kind_ == kind::read) {
    if (address_ + i >= media_.size() && i == 0)
      ++mistakes_.outside;
    return std::to_integer<std::uint32_t>(media_[(address_ + i) % media_.size()]);
  }
  if (kind_ == kind::program)
    take_data(static_cast<std::byte>(mosi));
  return nothing;
}

// A program's byte goes into the page buffer, round and round.
inline void model::take_data(std::byte data) noexcept {
  const std::uint64_t i = count_ - 1 - header_;
  if (config_.like_qemu) {
    std::byte& cell = media_[(address_ + i) % media_.size()];
    if (latch_)
      cell &= data;
    return;
  }
  page_[(address_ + i) % config_.chip.page] = data;
}

inline void model::deselect() noexcept {
  switch (kind_) {
  case kind::plain:
    release_plain();
    break;
  case kind::program:
    run_program();
    break;
  case kind::erase:
    run_erase();
    break;
  default:
    break;
  }
  kind_ = kind::ignored;
}

inline void model::release_plain() noexcept {
  const bool enabled = std::exchange(reset_enabled_, false);
  switch (opcode_) {
  case 0x04:
    latch_ = false;
    return;
  case 0x06:
    latch_ = true;
    return;
  case 0x66:
    reset_enabled_ = true;
    return;
  case 0x99:
    if (!enabled)
      return;
    if (busy()) {
      ++mistakes_.resets_while_busy;
      damage(under_way_);
    }
    reset_state();
    deaf_until_ = clock_.now() + detail::reset_time;
    return;
  case 0xab:
    powered_down_ = false;
    return;
  case 0xb7:
    if (config_.four_mode_needs_latch && !latch_)
      return;
    four_mode_ = true;
    if (config_.four_mode_needs_latch)
      latch_ = false;
    return;
  case 0xb9:
    powered_down_ = true;
    return;
  case 0xe9:
    four_mode_ = false;
    return;
  default: // the one that clears the part's failure flags
    status_flags_ = flag_flags_ = 0;
    return;
  }
}

// --- programs and erases ---------------------------------------------------------------------

inline bool model::begin(range touched, range damaged, duration_range takes,
                         std::uint8_t failure) noexcept {
  if (!latch_) {
    ++mistakes_.without_latch;
    return false;
  }
  const bool hit = protected_.bytes != 0 && touched.first < protected_.first + protected_.bytes &&
                   protected_.first < touched.first + touched.bytes;
  const fault how = std::exchange(fault_, fault::none);
  if (hit) {
    if (config_.chip.failures == failure_flags::flag_status)
      flag_flags_ |= static_cast<std::uint8_t>(failure | flag_bit::protected_range);
    else if (config_.protected_clears_latch)
      latch_ = false;
    return false;
  }
  if (how == fault::ignored)
    return false;
  if (cut_armed_ && cut_after_-- == 0) {
    damage(damaged);
    powered_ = cut_armed_ = false;
    return false;
  }
  if (!config_.like_qemu) {
    busy_ = true;
    under_way_ = damaged;
    busy_until_ = clock_.now() + (pace_ == pace::typical ? takes.typical
                                  : pace_ == pace::most  ? takes.most
                                                         : takes.most * 2);
  }
  if (how == fault::none)
    return true;
  damage(touched);
  if (how == fault::flagged) {
    failed_ = true;
    if (config_.chip.failures == failure_flags::flag_status)
      flag_flags_ |= failure;
    else if (config_.chip.failures != failure_flags::none)
      status_flags_ |=
          failure == flag_bit::erase_failed ? status_bit::erase_failed : status_bit::program_failed;
  }
  return false;
}

inline void model::run_program() noexcept {
  if (count_ <= header_) {
    ++mistakes_.short_commands;
    return;
  }
  if (address_ >= media_.size())
    ++mistakes_.outside;
  const std::uint32_t page = config_.chip.page;
  const std::uint64_t start = address_ % media_.size(), sent = count_ - header_;
  const std::uint64_t page_start = start - start % page;
  const range whole{page_start, page};
  range touched{start, sent};
  if (start % page + sent > page) {
    ++mistakes_.page_overruns;
    touched = whole;
  }
  const range damaged = config_.damage == flash::cut_damage::whole_page ? whole : touched;
  if (config_.like_qemu) {
    if (begin(touched, damaged, {}, flag_bit::program_failed))
      ++pages_;
    return;
  }

  // Programmed before: a unit with a bit cleared already.
  const std::uint32_t unit = config_.ecc == ecc_rule::none ? 1 : detail::ecc_unit;
  const std::uint64_t from = touched.first - touched.first % unit;
  const auto cells = media_.subspan(from, touched.first + touched.bytes - from);
  const bool again =
      latch_ && std::ranges::any_of(cells, [](std::byte cell) { return cell != std::byte{0xff}; });
  if (again) {
    ++mistakes_.double_programs;
    if (config_.ecc == ecc_rule::second_fails)
      fault_ = fault::flagged;
    if (config_.ecc == ecc_rule::second_drops)
      ++corrections_lost_;
  }
  if (!begin(touched, damaged, config_.chip.page_takes, flag_bit::program_failed))
    return;
  ++pages_;
  for (std::uint32_t i = 0; i < page; ++i)
    media_[page_start + i] &= page_[i];
}

inline void model::run_erase() noexcept {
  if (count_ != header_) {
    ++mistakes_.short_commands;
    return;
  }
  if (address_ >= media_.size())
    ++mistakes_.outside;
  const std::uint64_t address = address_ % media_.size();
  range unit{address - address % erase_->bytes, erase_->bytes};
  if (unit.first != address)
    ++mistakes_.misaligned_erases;
  if (config_.like_qemu)
    unit = {address, std::min<std::uint64_t>(erase_->bytes, media_.size() - address)};
  if (!begin(unit, unit, erase_->takes, flag_bit::erase_failed))
    return;
  ++erases_;
  std::ranges::fill(media_.subspan(unit.first, unit.bytes), std::byte{0xff});
}

} // namespace vtr::spi_nor::testing
