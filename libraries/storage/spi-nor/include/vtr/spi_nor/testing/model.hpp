// A serial NOR flash part as a register model behind spi::sim::controller: a driver's twin,
// and what a test takes away from the driver. Written from Winbond's W25Q128JV data sheet
// (revision I; sections in brackets) where it says something, and otherwise from what Linux's
// `drivers/mtd/spi-nor/` handles; what neither says is marked "assumed".
//
// - Commands: 9Fh, 5Ah, 05h, 06h, 04h, 03h, 0Bh, 02h, the erase opcodes, ABh, B9h, 66h and
//   99h, 13h, 0Ch, 12h and the erases' own forms, B7h, E9h; 70h and 50h, 30h, or 82h on a
//   part with those flags. Others are ignored and counted.
// - A program or erase takes effect when the chip select is released [8], after its whole
//   address and, for a program, at least a byte. Without the write enable latch it is ignored
//   [8.2.1]. The latch is cleared when one ends [6.5].
// - A program past the end of its page goes on at the page's start, and more than a page
//   replaces what was sent first [8.2.13]. It only clears bits.
// - An erase takes the unit that holds its address (assumed).
// - While it is busy the part ignores all but status reads [8].
// - A part that is switched off, in power-down [8.2.21], or not there drives nothing: the
//   controller reads all ones.
//
// What a driver did that a part would let pass without a word is counted in mistakes().
//
// The model has no time of its own: it takes the clock's at each transaction's start and end.
// The status byte a read gives first is the one of its start, later ones that of its end.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/flash/memory_device.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi_nor/commands.hpp>
#include <vtr/spi_nor/part.hpp>
#include <vtr/time/time.hpp>

namespace vtr::spi_nor::testing {

// What the part does with the second program of a unit it corrects errors over (Infineon
// S25FS256T): it fails, or programs and corrects no longer there.
enum class ecc_rule : std::uint8_t { none, second_fails, second_drops };

// How long a program or erase takes.
enum class pace : std::uint8_t { typical, most, longer }; // longer: twice the most

// How the next program or erase fails.
enum class fault : std::uint8_t {
  none,
  ignored, // nothing happens; the latch stays set
  flagged, // the cells are wrong, the part's failure flag is set and the latch stays set
  silent,  // the cells are wrong and the part says that all is well (assumed)
};

// What the part is like.
struct model_config {
  jedec_id id{0xef, {0x40, 0x18}};
  // What it says of itself; empty: 5Ah reads zeros.
  std::span<const std::byte> sfdp{};
  // What it does, whatever `sfdp` says. `address` is not looked at.
  part chip{};
  bool busy_in_status = true;    // false: only the flag status register says it
  bool latch_late = false;       // the status shows the latch once more after it shows ready
  ecc_rule ecc = ecc_rule::none; // over 16-byte units
  flash::cut_damage damage = flash::cut_damage::own_range; // of a power cut and of a reset
  bool protected_clears_latch = false; // a refused program clears the latch (assumed)
  bool four_mode_needs_latch = false;  // B7h works after 06h only
  // As QEMU's m25p80 differs from a part: never busy, the latch stays set after a program or
  // an erase, a program runs on into the next page, an erase starts at its very address.
  bool like_qemu = false;
  std::uint64_t seed = 1; // of the damage

  static constexpr std::uint32_t largest_page = 512;
  // An array, and pages that the model has room for.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return chip.bytes != 0 && std::has_single_bit(chip.page) && chip.page <= largest_page;
  }
};

// What a driver did wrong. A part shows none of it.
struct model_mistakes {
  std::uint32_t unknown = 0;           // an opcode the part does not have
  std::uint32_t while_busy = 0;        // a command it ignored because it was busy
  std::uint32_t without_latch = 0;     // a program or erase with no write enable before it
  std::uint32_t short_commands = 0;    // released before the address or the data was there
  std::uint32_t page_overruns = 0;     // a program past the end of its page
  std::uint32_t misaligned_erases = 0; // an erase at an address inside a unit
  std::uint32_t double_programs = 0;   // a byte, or an ECC unit, programmed again
  std::uint32_t outside = 0;           // an address past the array
  std::uint32_t resets_while_busy = 0; // 99h during a program or erase
  friend bool operator==(const model_mistakes&, const model_mistakes&) = default;
};

// See the header comment.
class model final : public spi::sim::target {
public:
  // `media` is the array: chip.bytes bytes, which hold what the part held before. A
  // configuration that is not valid() panics.
  model(time::clock_ref clock, std::span<std::byte> media, const model_config& config) noexcept;

  // --- spi::sim::target ---
  void select(const spi::device_config& config, std::uint32_t hz) noexcept override;
  std::uint32_t exchange(std::uint32_t mosi) noexcept override;
  void deselect() noexcept override;

  // --- what a test does to the part ---
  void set_pace(pace speed) noexcept { pace_ = speed; }
  // The program or erase under way, or the next, ends only at unstick().
  void stick() noexcept { stuck_ = true; }
  void unstick() noexcept;
  // The part is busy from now on for `length`, as after a reset of the board alone.
  void be_busy(time::duration length) noexcept;
  void fail_next(fault how) noexcept { fault_ = how; }
  // Programs and erases that touch the range are not executed. `status_bits` is what the
  // status register shows of it: 0 for protection that does not show there [7.1.5, 7.1.6].
  void protect(std::uint64_t first, std::uint64_t bytes, std::uint8_t status_bits) noexcept;
  void power_down() noexcept { powered_down_ = true; }
  void set_four_mode(bool on) noexcept { four_mode_ = on; }
  // Sets failure flags, as a failure before the driver's time left them.
  void set_flags(std::uint8_t status_bits, std::uint8_t flag_bits) noexcept;
  // The power goes off in the middle of the program or erase command that comes after `step`
  // others; what it touched is damaged.
  void cut_at(unsigned step) noexcept;
  [[nodiscard]] bool powered() const noexcept { return powered_; }
  void power_on() noexcept;

  // --- what it saw ---
  [[nodiscard]] const model_mistakes& mistakes() const noexcept { return mistakes_; }
  [[nodiscard]] std::uint32_t pages() const noexcept { return pages_; }
  [[nodiscard]] std::uint32_t erases() const noexcept { return erases_; }
  [[nodiscard]] std::uint32_t corrections_lost() const noexcept { return corrections_lost_; }
  [[nodiscard]] bool four_mode() const noexcept { return four_mode_; }
  [[nodiscard]] bool busy() noexcept;
  [[nodiscard]] bool latch() const noexcept { return latch_; }
  // How often a command with this opcode came, heeded or not.
  [[nodiscard]] std::uint32_t count(std::uint8_t opcode) const noexcept { return counts_[opcode]; }

private:
  struct range {
    std::uint64_t first = 0, bytes = 0;
  };
  enum class kind : std::uint8_t { ignored, plain, status, flags, id, sfdp, read, program, erase };

  void decode(std::uint8_t opcode) noexcept;
  void release_plain() noexcept;
  void take_data(std::byte data) noexcept;
  void run_program() noexcept;
  void run_erase() noexcept;
  // Whether a program or erase of `touched` is to happen; if so it has begun, `takes` long.
  bool begin(range touched, range damaged, duration_range takes, std::uint8_t failure) noexcept;
  void damage(range r) noexcept;
  void finish() noexcept; // of the program or erase under way
  void reset_state() noexcept;
  [[nodiscard]] std::uint8_t status() noexcept;
  [[nodiscard]] std::uint8_t flags() noexcept;

  time::clock_ref clock_;
  std::span<std::byte> media_;
  model_config config_;
  random::seeded_source noise_;
  model_mistakes mistakes_;
  std::array<std::uint32_t, 256> counts_{};
  std::uint32_t pages_ = 0, erases_ = 0, corrections_lost_ = 0;

  // The part's state.
  bool powered_ = true, powered_down_ = false, four_mode_ = false;
  bool latch_ = false, latch_shows_ = false; // latch_shows_: see model_config::latch_late
  bool reset_enabled_ = false;               // 66h came last
  std::uint8_t protection_ = 0, status_flags_ = 0, flag_flags_ = 0;
  range protected_;
  time::instant deaf_until_{};
  // The program or erase under way: until when, what a cut or reset damages, and whether it
  // has failed, which leaves the latch set.
  bool busy_ = false, stuck_ = false, failed_ = false;
  time::instant busy_until_{};
  range under_way_;
  pace pace_ = pace::typical;
  fault fault_ = fault::none;
  bool cut_armed_ = false;
  unsigned cut_after_ = 0;

  // The transaction under way.
  kind kind_ = kind::ignored;
  std::uint8_t opcode_ = 0, first_status_ = 0, first_flags_ = 0;
  std::uint32_t count_ = 0;                      // bytes so far
  std::uint32_t address_bytes_ = 0, header_ = 0; // header_: with the opcode and dummies
  std::uint64_t address_ = 0;
  const erase_type* erase_ = nullptr;
  std::array<std::byte, model_config::largest_page> page_{};
};

} // namespace vtr::spi_nor::testing

#include <vtr/spi_nor/testing/detail/model_impl.hpp> // IWYU pragma: export
