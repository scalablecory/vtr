// One value that a program keeps on a disk or in flash (decision 0245): the old one or the new
// one is there after a power cut, and nothing of anybody else's is written over.
//
//   auto kept = kept::value<settings>(chip, {.name = "thermostat"});
//   settings now = co_await kept.load_or(settings{});
//   co_await kept.save(now); // when it returns, a power cut cannot take it away
//
// The place holds two copies, which take turns, and knows them by the program's name:
// - in flash, two erase units, from unit `at` on;
// - on blocks, 16 KiB from block `at` on: for each copy `room` bytes, and 4096 for its mark. That
//   is 32 blocks of 512 bytes or 4 of 4096, unless `room` says otherwise.
//
// What a cut leaves. On blocks: the old value or the new one, however many cuts there are. In
// flash: the same, unless four saves in a row are broken off; the README says why, and on what
// that rests. A value whose save did not return may be seen, and the one before it again.
//
// A copy that is broken, or that the medium cannot read, as most disks answer for a sector that a
// cut has torn. Then the other copy is the right one: load() gives it, and the next save() writes
// over the broken one. But a copy that was saved long ago can go bad too, and then the other one
// is the value before it: may_be_older() is true.
//
// Whose place it is. Flash that reads as a new chip is taken by the first save. Everything else
// that is not of this name is refused with `foreign`, a block of zeros too: many files have
// them. claim() takes a place whatever is there. Call it only when a person has said so.
//
// Making the object reads nothing and allocates nothing. The device must outlive it, and it its
// calls. One call at a time: a second one panics.
//
// Each call takes its memory from alloc::pages until it ends: one page, or what the value
// needs. Throws: the device's failures, as it throws them, and those that it returns as values,
// canceled among them; `out_of_space` (no_buffer_space) without memory; and
//   invalid_argument (kept::error::no_room)       the place is not on the device, which may not
//                                                 be open, or the value does not fit in it
//   invalid_argument (kept::error::not_aligned)   see on_blocks
//   invalid_argument (kept::error::small_page)    see in_flash
//   state_conflict (kept::error::foreign)         see above; nothing was written
//   state_conflict (kept::error::other_version)   see load(); nothing was written
//   malformed_data (kept::error::damaged)         both copies are broken: claim() starts anew
//   io_failure (io_failure)                       also when one copy cannot be read and the other
//                                                 one is none: claim() writes over both
// After a save() or claim() that failed, the old value stands or the new one. Call it again.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/flash/flash.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/kept/detail/place.hpp>
#include <vtr/kept/error.hpp>

namespace vtr::kept {

// A name for a place: a literal of 1 to 32 bytes, which the compiler checks. It stands in the
// place in full. Two programs, and two values of one program, need two names.
class place_name {
public:
  template <std::size_t N>
  consteval place_name(const char (&text)[N]) {
    static_assert(N >= 2 && N <= detail::name_bytes + 1, "a name has 1 to 32 bytes");
    for (std::size_t i = 0; i + 1 < N; ++i)
      bytes_[i] = static_cast<std::byte>(text[i]);
  }
  [[nodiscard]] constexpr const detail::name_field& bytes() const noexcept { return bytes_; }

private:
  detail::name_field bytes_{};
};

// A block's number. It has no default: block 0 is where a disk's partition table is.
struct block_number {
  constexpr block_number(std::uint64_t number) noexcept : value(number) {}
  std::uint64_t value;
};

// Where a value is kept on blocks. `at` counts the device's own blocks. The place has to begin at
// a multiple of 4096 bytes, since a cut can damage that much around a block of 512: there `at` is
// a multiple of 8, and with blocks of 4096 it is any number. On a slice or a partition it counts
// from its start, which should be such a multiple too: nobody here can check it. `version`:
// change it with the type (load()). `room`: the bytes for each of the two copies, a head of 64
// bytes included, rounded up to a multiple of 4096. It says where the second copy is, so it can
// never change.
struct on_blocks {
  block_number at;
  place_name name;
  std::uint32_t version = 1;
  std::uint32_t room = 4096;
};
// The same in flash, `at` in erase units. `page`: the bytes that a power cut during a write can
// damage, a page of the chip. A copy and its nine marks each have pages of their own, so a value
// has 1728 bytes in an erase unit of 4096. For a chip with smaller erase units that damages only
// what it was writing, make `page` smaller, down to 32. One that is smaller than what the device
// says of itself (flash::geometry::page) is refused. It says where the marks are, so it can
// never change.
struct in_flash {
  place_name name;
  std::uint64_t at = 0;
  std::uint32_t version = 1;
  std::uint32_t page = 256;
};

// Whether each byte of a T is part of a member. A constant expression cannot read one that is
// not, floating point or not.
template <class T>
concept no_unused_bytes = requires {
  typename std::integral_constant<signed char,
                                  std::bit_cast<std::array<signed char, sizeof(T)>>(T{})[0]>;
};

// A T that `Medium` keeps; made by value().
template <class T, class Medium>
class kept_value {
  static_assert(std::is_trivially_copyable_v<T>,
                "a kept type is copied as its bytes: no pointers, no std::string");
  static_assert(no_unused_bytes<T>,
                "a kept type has bytes that belong to no member, or T{} is no constant. Put the "
                "larger members first, or give the bytes a name (std::uint8_t spare[3] = {};). "
                "Then a member that is added always changes the size, which load() sees");

public:
  kept_value(Medium medium, const place_name& name, std::uint32_t version) noexcept
      : place_(medium, name.bytes()), version_(version) {}
  kept_value(const kept_value&) = delete;
  kept_value& operator=(const kept_value&) = delete;

  // The value in force, or nothing when none was ever saved here. Writes nothing. Throws
  // other_version when it was saved with another version, or as a type of another size. Two
  // members of one size that changed places, or a number that means something else now, nobody
  // can see: then change the version by hand.
  //
  // The bytes are the medium's: a checksum guards them against accidents, not against somebody
  // who writes there. Check what a wrong number would harm.
  [[nodiscard]] task<std::optional<T>> load() { return load_bytes<T>(version_, false); }
  // The same, with `otherwise` in place of nothing.
  [[nodiscard]] task<T> load_or(T otherwise) {
    const std::optional<T> found = co_await load();
    co_return found.value_or(otherwise);
  }
  // Whether the medium has lost a copy, so that what the last load gave, in each of its forms, may
  // be the value before the one that was saved last. Worth a line in the program's log. A save()
  // cures it. A cut during a save is no such loss and leaves this false. Two can make it true for
  // nothing: a copy that the chip or the disk says it cannot read, in flash always and on blocks
  // when its mark cannot be read either.
  [[nodiscard]] bool may_be_older() const noexcept { return place_.may_be_older(); }

  // The value that an older program saved, with its type and version. After it, save() may
  // write the new type over it. Without it, save() refuses: a program that was put back to an
  // older version would wipe the settings of the newer one.
  template <class Old>
  [[nodiscard]] task<std::optional<Old>> load_as(std::uint32_t version) {
    static_assert(std::is_trivially_copyable_v<Old>);
    return load_bytes<Old>(version, true);
  }

  // When it returns, `value` is there after the next power cut. It writes nothing for the value
  // that this object saved last. But the first save after a start or a failure writes a copy even
  // of the value that is there: a program that starts often compares with what it loaded.
  [[nodiscard]] task<void> save(T value) {
    const auto bytes = std::bit_cast<std::array<std::byte, sizeof(T)>>(value);
    co_await place_.save(bytes, version_);
  }

  // Makes the place this program's, with nothing in it, whatever is there. For a person to ask
  // for, or for a device that is set up where it is made.
  [[nodiscard]] task<void> claim() { return place_.claim(version_); }

private:
  template <class U>
  task<std::optional<U>> load_bytes(std::uint32_t version, bool to_replace) {
    std::array<std::byte, sizeof(U)> bytes{};
    const bool found = co_await place_.load(bytes, version, to_replace);
    if (!found)
      co_return std::nullopt;
    co_return std::bit_cast<U>(bytes);
  }

  detail::place<Medium> place_;
  std::uint32_t version_;
};

// The value of type T that is kept in this place of `disk` or `chip`.
template <class T, io::block_device D>
[[nodiscard]] auto value(D& disk, const on_blocks& where) noexcept {
  using medium = detail::block_medium<D>;
  return kept_value<T, medium>(medium(disk, where.at.value, where.room), where.name, where.version);
}
template <class T, flash::device D>
[[nodiscard]] auto value(D& chip, const in_flash& where) noexcept {
  using medium = detail::flash_medium<D>;
  return kept_value<T, medium>(medium(chip, where.at, where.page), where.name, where.version);
}

} // namespace vtr::kept
