// Partition tables (decision 0051): MBR (with extended partitions) and GPT (UEFI 2.10
// section 5), parsed from untrusted disk bytes.
//
// Sans-I/O parsers over byte spans (parse_mbr, parse_gpt_header, parse_gpt_entry), and
// read_table(), a coroutine that reads a disk through any io::block_device and returns
// its partitions:
//   - LBA 0 is read as an MBR. One with a protective entry (type 0xEE) means GPT, and
//     the GPT must be valid: a disk whose GPT is damaged beyond both headers is an error,
//     never read as the MBR's partitions (a hybrid MBR's other entries are ignored).
//   - GPT: the primary header (LBA 1) and its entry array are checked (signature,
//     revision 1.x, header size, header CRC32, MyLBA, usable range inside the disk, entry
//     array outside it, entry size 128 * 2^n, entry array CRC32); the backup header (at the
//     primary's AlternateLBA, or the last LBA when the primary is unusable) is checked the
//     same way, its MyLBA being that LBA and its AlternateLBA 1. The primary is used when
//     valid, else the backup; table::primary and table::backup say what is with each.
//   - Entries: unused ones (zero type GUID) skipped; a used one must lie within the usable
//     range with first <= last and overlap no other, or the table is refused (corrupt).
//     The first MaxPartitions are kept; the rest are counted in `dropped`. Each of those is
//     compared with the kept ones, and not with one another, which would take memory for all:
//     so what is given overlaps nothing in the table, and two dropped ones may overlap.
//   - MBR: four primary entries (status 0x00 or 0x80, start and length within the disk,
//     no overlaps); an extended partition (0x05, 0x0F, 0x85) is followed through its EBR
//     chain, each EBR and logical partition inside the extended partition, at most
//     max_logical links (a loop ends there, refused as corrupt).
// A disk whose LBA 0 has no 0x55AA signature, an MBR with no partitions, or a volume boot
// record (is_volume_boot_record: FAT, exFAT, NTFS) whose boot code makes the entries
// invalid, is kind::none (an unpartitioned disk: a file system starts at LBA 0). A
// logical partition must end before the next EBR, and GPT's usable range must exclude
// both headers, so no partition covers the table's own blocks.
//
// Everything is bounded: one caller-supplied lease of at least one block is the only
// buffer; the result is a fixed table. No allocation; frames: read_table's and one child
// per GPT header read (see the README).
//
// This is for code that has its own buffers and looks at each error. A program that wants its
// partition by its name, or a table on a new card, takes disk.hpp.
//
// The bodies of the parsers and of read_table are in detail/partition_impl.hpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/block/slice.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/crc32.hpp>

namespace vtr::partition {

// A GUID as stored on disk (the first three fields little-endian, UEFI 2.10 appendix A).
struct guid {
  std::array<std::uint8_t, 16> bytes{};
  friend constexpr bool operator==(const guid&, const guid&) = default;
  [[nodiscard]] constexpr bool is_zero() const noexcept {
    for (auto b : bytes)
      if (b)
        return false;
    return true;
  }
  // From the registry form "C12A7328-F81F-11D2-BA4B-00A0C93EC93B" (36 characters); a
  // malformed string gives the zero GUID.
  static constexpr guid parse(const char* s) noexcept {
    guid g{};
    // Byte order of the text's 16 bytes on disk.
    constexpr int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    std::uint8_t text[16]{};
    int n = 0;
    for (int i = 0; s[i] != 0; ++i) {
      if (s[i] == '-')
        continue;
      const auto hex = [](char c) -> int {
        return c >= '0' && c <= '9'   ? c - '0'
               : c >= 'a' && c <= 'f' ? c - 'a' + 10
               : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                      : -1;
      };
      const int h = hex(s[i]);
      if (h < 0 || n >= 32)
        return {};
      text[n / 2] = static_cast<std::uint8_t>(text[n / 2] | (h << ((n % 2) ? 0 : 4)));
      ++n;
    }
    if (n != 32)
      return {};
    for (int i = 0; i < 16; ++i)
      g.bytes[order[i]] = text[i];
    return g;
  }
};

namespace type_guid {
inline constexpr guid efi_system = guid::parse("C12A7328-F81F-11D2-BA4B-00A0C93EC93B");
inline constexpr guid basic_data = guid::parse("EBD0A0A2-B9E5-4433-87C0-68B6B72699C7");
inline constexpr guid linux_data = guid::parse("0FC63DAF-8483-4772-8E79-3D69D8477DE4");
// Of this project, for bytes that only one program understands. Systems that do not know a type
// leave its partition alone, where Windows offers to format a `basic_data` one that it cannot read.
inline constexpr guid program_data = guid::parse("92EC014F-2CF7-4272-AA7C-B2D9AD91DEB0");
} // namespace type_guid

enum class error : std::uint8_t {
  too_short,    // fewer bytes than the structure
  no_signature, // no 0x55AA, or no "EFI PART"
  bad_revision, // GPT revision other than 1.x
  bad_size,     // a header or entry size out of range
  bad_crc,      // a header or entry array CRC32 that does not match
  bad_lba,      // MyLBA not where the header was read, or LBAs outside the disk
  bad_entry,    // an entry outside the usable range, reversed, or two that overlap
  loop,         // an EBR chain longer than max_logical (a loop)
  io,           // the device failed a read
};
// What happened, for the person who runs the program. read_table() gives the error of the
// first copy that it tried, and one changed bit can make a table look like another kind: the
// text says what was seen, not why.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::too_short:
    return "too few bytes were read to hold a partition table";
  case error::no_signature:
    return "the partition table is damaged or gone: the mark that it starts or ends with is "
           "missing";
  case error::bad_revision:
    return "the partition table is damaged, or of a newer kind than this program knows";
  case error::bad_size:
    return "the partition table gives a wrong size for itself, or one that is not supported";
  case error::bad_crc:
    return "the partition table is damaged: its checksum does not match";
  case error::bad_lba:
    return "the partition table does not fit this disk: it may be a copy of a larger one";
  case error::bad_entry:
    return "a partition overlaps another or ends outside the disk, which may be a copy of a "
           "larger one";
  case error::loop:
    return "the partition table is damaged: its list of partitions does not end";
  case error::io:
    return "the disk could not be read: check it and its connection";
  }
  return "unknown error";
}

// The codes as details of a vtr failure (decision 0096), for a caller that throws one.
inline constexpr error_domain partition_error_domain{
    "partition",
    [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return partition_error_domain; }

constexpr errc to_errc(error why) noexcept {
  switch (why) {
  case error::io:
    return errc::io_failure;
  case error::bad_revision:
    return errc::unsupported;
  case error::too_short:
    return errc::invalid_argument;
  case error::no_signature:
  case error::bad_size:
  case error::bad_crc:
  case error::bad_lba:
  case error::bad_entry:
  case error::loop:
    break;
  }
  return errc::malformed;
}

// --- MBR -----------------------------------------------------------------------------------
struct mbr_entry {
  std::uint8_t status = 0;
  std::uint8_t type = 0;
  std::uint32_t first = 0; // LBA
  std::uint32_t count = 0; // blocks
  [[nodiscard]] constexpr bool used() const noexcept { return type != 0 && count != 0; }
  [[nodiscard]] constexpr bool extended() const noexcept {
    return type == 0x05 || type == 0x0f || type == 0x85;
  }
};
struct mbr {
  std::array<mbr_entry, 4> entries{};
  std::uint32_t disk_signature = 0;
  [[nodiscard]] constexpr bool protective() const noexcept {
    for (const auto& e : entries)
      if (e.type == 0xee)
        return true;
    return false;
  }
  [[nodiscard]] constexpr bool empty() const noexcept {
    for (const auto& e : entries)
      if (e.used())
        return false;
    return true;
  }
};

inline constexpr std::size_t mbr_entry_offset = 446;

namespace detail {
constexpr mbr_entry entry_at(std::span<const std::byte> s, std::size_t off) noexcept {
  return {std::to_integer<std::uint8_t>(s[off]), std::to_integer<std::uint8_t>(s[off + 4]),
          load_le32(s.data() + off + 8), load_le32(s.data() + off + 12)};
}
constexpr bool overlap(std::uint64_t a0, std::uint64_t an, std::uint64_t b0,
                       std::uint64_t bn) noexcept {
  return a0 < b0 + bn && b0 < a0 + an;
}
} // namespace detail

// LBA 0. Entries are checked against a disk of `disk_blocks` blocks unless the MBR is
// protective (its 0xEE entry may claim more than the disk, UEFI 5.2.3).
constexpr std::expected<mbr, error> parse_mbr(std::span<const std::byte> s,
                                              std::uint64_t disk_blocks) noexcept;

// Whether a block with the 0x55AA signature is a volume boot record rather than an MBR:
// the boot sector of an unpartitioned FAT, exFAT or NTFS volume. exFAT and NTFS name
// themselves at byte 3; FAT has a jump instruction and a BIOS parameter block whose
// fields are in range (as Linux's msdos parser checks). Its boot code may reach into the
// bytes an MBR keeps its entries in (exFAT's 0xF4 fill, Windows' messages), so read_table
// asks this when those entries are not valid.
constexpr bool is_volume_boot_record(std::span<const std::byte> s) noexcept;

// --- GPT -----------------------------------------------------------------------------------
struct gpt_header {
  std::uint32_t revision = 0, header_size = 0;
  std::uint64_t my_lba = 0, alternate_lba = 0, first_usable = 0, last_usable = 0;
  guid disk_guid{};
  std::uint64_t entries_lba = 0;
  std::uint32_t entry_count = 0, entry_size = 0, entries_crc = 0;
  [[nodiscard]] constexpr std::uint64_t entry_bytes() const noexcept {
    return std::uint64_t{entry_count} * entry_size;
  }
};

// The largest entry array read (UEFI asks for at least 16 KiB; 1 MiB bounds the reading).
inline constexpr std::uint64_t max_entry_bytes = 1u << 20;

// A header block read at `lba` of a disk of `disk_blocks` blocks of `block_size` bytes.
// Checks everything but the entry array's CRC (the array is elsewhere).
constexpr std::expected<gpt_header, error> parse_gpt_header(std::span<const std::byte> s,
                                                            std::uint64_t lba,
                                                            std::uint64_t disk_blocks) noexcept;

struct gpt_entry {
  guid type{}, unique{};
  std::uint64_t first = 0, last = 0, attributes = 0;
  std::array<char16_t, 36> name{}; // UTF-16LE, NUL-padded
  [[nodiscard]] constexpr bool used() const noexcept { return !type.is_zero(); }
};
constexpr gpt_entry parse_gpt_entry(std::span<const std::byte> s) noexcept;

// --- the table -------------------------------------------------------------------------------
enum class kind : std::uint8_t { none, mbr, gpt };

// What is with one of a GPT's two copies, a header and its entries.
enum class copy_state : std::uint8_t {
  absent,     // the disk has no GPT
  sound,      // read, and all of it holds
  damaged,    // read, and it does not hold: a tool that repairs partition tables can write it anew
  unreadable, // the disk failed a read, which says nothing about the copy: read it again
  foreign,    // the second one holds, but is not the first one's: of another disk or another size
};
// The same for a person, as the end of "the second copy of the table ...".
[[nodiscard]] constexpr const char* describe(copy_state state) noexcept {
  switch (state) {
  case copy_state::absent:
    return "does not exist";
  case copy_state::sound:
    return "is sound";
  case copy_state::damaged:
    return "is damaged";
  case copy_state::unreadable:
    return "could not be read, and may be sound";
  case copy_state::foreign:
    return "belongs to another disk";
  }
  return "is in an unknown state";
}

// The name of a partition as UTF-8, to print.
class small_text {
public:
  [[nodiscard]] constexpr const char* c_str() const noexcept { return bytes_.data(); }
  constexpr operator std::string_view() const noexcept { return {bytes_.data(), size_}; }
  [[nodiscard]] constexpr bool empty() const noexcept { return size_ == 0; }
  // Adds a character below 110000h, and nothing when it does not fit.
  constexpr void append(char32_t one) noexcept {
    const std::size_t more = one < 0x80 ? 1 : one < 0x800 ? 2 : one < 0x10000 ? 3 : 4;
    if (more >= bytes_.size() - size_)
      return;
    if (more == 1) {
      bytes_[size_++] = static_cast<char>(one);
      return;
    }
    bytes_[size_++] = static_cast<char>((0xf00u >> more & 0xffu) | (one >> (6 * (more - 1))));
    for (std::size_t left = more - 1; left-- > 0;)
      bytes_[size_++] = static_cast<char>(0x80u | (one >> (6 * left) & 0x3fu));
  }

private:
  std::array<char, 36 * 3 + 1> bytes_{}; // a unit of UTF-16 is at most three bytes
  std::size_t size_ = 0;
};

struct partition_info {
  std::uint64_t first = 0, count = 0; // LBA and length in blocks
  std::uint8_t mbr_type = 0;          // MBR: the type byte; GPT: 0
  bool bootable = false;              // MBR: status 0x80
  bool logical = false;               // MBR: inside the extended partition
  // Its place in the table, as Linux and most tools count: the GPT's entries from 1 on; an MBR's
  // four from 1 to 4, and those inside an extended partition from 5 on.
  std::uint16_t number = 0;
  guid type{}, unique{};           // GPT
  std::uint64_t attributes = 0;    // GPT
  std::array<char16_t, 36> name{}; // GPT

  // The name for a person; empty in an MBR, which has none. A stranger wrote it: a control
  // character, or half of a pair, is shown as U+FFFD.
  [[nodiscard]] constexpr small_text name_text() const noexcept;
  // What the type says that it is for ("EFI system", "Linux data"), or "unknown". No promise about
  // what is in it.
  [[nodiscard]] constexpr const char* type_name() const noexcept;
  // The partition as a disk of its own, with its blocks counted from 0. `disk`, which outlives it,
  // is the one that the table was read from.
  // Throws: `invalid_argument` (out_of_range) when the disk does not have these blocks.
  template <io::block_device D>
  [[nodiscard]] block::slice<D> on(D& disk) const;
};

template <std::size_t MaxPartitions = 16>
struct table {
  kind k = kind::none;
  std::array<partition_info, MaxPartitions> parts{};
  std::size_t count = 0;
  std::size_t dropped = 0; // valid partitions past MaxPartitions
  // GPT: each copy. The partitions are the primary's when that is sound, else the backup's.
  copy_state primary = copy_state::absent, backup = copy_state::absent;
  // GPT: both copies are sound and do not say the same, so one of them is old: a tool wrote
  // one and was stopped before the other, or wrote only one. The partitions are the
  // primary's; only a person can say which copy is the wanted one.
  bool copies_differ = false;
  guid disk_guid{};
  std::uint32_t disk_signature = 0; // MBR
  [[nodiscard]] std::span<const partition_info> partitions() const noexcept {
    return {parts.data(), count};
  }
  // The first partition with that name, in UTF-8, among those that were kept. Large and small
  // letters are different ones.
  [[nodiscard]] constexpr std::optional<partition_info> find(std::string_view name) const noexcept;
};

inline constexpr unsigned max_logical = 64;

namespace detail {
// Reads one block into the scratch lease (emptied first), the lease coming back either way.
template <io::block_device D>
task<io::result<std::span<const std::byte>>> read_block(D& d, vtr::lease& scratch,
                                                        std::uint64_t lba);

struct gpt_found {
  gpt_header h;
  bool ok = false;
};

// One header and its entry array, checked; entries go to `t` when `keep`. `noinline`, as the next
// one: Clang would place its frame in read_table()'s, once for each call.
template <std::size_t N, io::block_device D>
[[gnu::noinline]] task<std::expected<gpt_header, error>>
read_gpt(D& d, vtr::lease& scratch, std::uint64_t lba, table<N>& t, bool keep);

template <std::size_t N, io::block_device D>
[[gnu::noinline]] task<std::expected<void, error>>
read_logical(D& d, vtr::lease& scratch, const mbr_entry& ext, table<N>& t, std::uint16_t& number);
} // namespace detail

// Reads the partition table of `d` (see the top of this file). `scratch`: a lease whose
// capacity holds at least one block (it comes back through the reference, emptied). The answer is
// error::io when no copy of a GPT is sound and the disk failed to read one: then nobody knows that
// the table is damaged.
template <std::size_t MaxPartitions = 16, io::block_device D>
task<std::expected<table<MaxPartitions>, error>> read_table(D& d, vtr::lease& scratch);

} // namespace vtr::partition

#include <vtr/partition/detail/names.hpp>          // IWYU pragma: export
#include <vtr/partition/detail/partition_impl.hpp> // IWYU pragma: export
