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
//     valid, else the backup; table::primary_ok and backup_ok say which were.
//   - Entries: unused ones (zero type GUID) skipped; a used one must lie within the usable
//     range with first <= last and overlap no other, or the table is refused (corrupt).
//     The first MaxPartitions are kept; the rest are counted in `dropped`.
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
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/endian.hpp>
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
                                              std::uint64_t disk_blocks) noexcept {
  if (s.size() < 512)
    return std::unexpected(error::too_short);
  if (s[510] != std::byte{0x55} || s[511] != std::byte{0xaa})
    return std::unexpected(error::no_signature);
  mbr m;
  m.disk_signature = load_le32(s.data() + 440);
  for (std::size_t i = 0; i < 4; ++i)
    m.entries[i] = detail::entry_at(s, mbr_entry_offset + 16 * i);
  if (m.protective())
    return m;
  for (std::size_t i = 0; i < 4; ++i) {
    const mbr_entry& e = m.entries[i];
    if (!e.used())
      continue;
    if ((e.status != 0 && e.status != 0x80) || e.first == 0 ||
        std::uint64_t{e.first} + e.count > disk_blocks)
      return std::unexpected(error::bad_entry);
    for (std::size_t j = 0; j < i; ++j)
      if (m.entries[j].used() &&
          detail::overlap(e.first, e.count, m.entries[j].first, m.entries[j].count))
        return std::unexpected(error::bad_entry);
  }
  return m;
}

// Whether a block with the 0x55AA signature is a volume boot record rather than an MBR:
// the boot sector of an unpartitioned FAT, exFAT or NTFS volume. exFAT and NTFS name
// themselves at byte 3; FAT has a jump instruction and a BIOS parameter block whose
// fields are in range (as Linux's msdos parser checks). Its boot code may reach into the
// bytes an MBR keeps its entries in (exFAT's 0xF4 fill, Windows' messages), so read_table
// asks this when those entries are not valid.
constexpr bool is_volume_boot_record(std::span<const std::byte> s) noexcept {
  if (s.size() < 512 || s[510] != std::byte{0x55} || s[511] != std::byte{0xaa})
    return false;
  const auto b = [&](std::size_t i) { return std::to_integer<std::uint8_t>(s[i]); };
  const auto named = [&](const char (&n)[9]) {
    for (int i = 0; i < 8; ++i)
      if (b(3 + i) != static_cast<std::uint8_t>(n[i]))
        return false;
    return true;
  };
  const bool jump = (b(0) == 0xeb && b(2) == 0x90) || b(0) == 0xe9;
  if (!jump)
    return false;
  if (named("EXFAT   ") || named("NTFS    "))
    return true;
  const std::uint32_t bps = load_le16(s.data() + 11);
  const std::uint32_t spc = b(13);
  const std::uint32_t reserved = load_le16(s.data() + 14);
  const std::uint32_t fats = b(16);
  const std::uint32_t media = b(21);
  return (bps == 512 || bps == 1024 || bps == 2048 || bps == 4096) && spc != 0 &&
         (spc & (spc - 1)) == 0 && reserved != 0 && fats != 0 && (media == 0xf0 || media >= 0xf8);
}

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
                                                            std::uint64_t disk_blocks) noexcept {
  if (s.size() < 92)
    return std::unexpected(error::too_short);
  constexpr char sig[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};
  for (int i = 0; i < 8; ++i)
    if (std::to_integer<char>(s[i]) != sig[i])
      return std::unexpected(error::no_signature);
  gpt_header h;
  h.revision = load_le32(s.data() + 8);
  h.header_size = load_le32(s.data() + 12);
  if ((h.revision >> 16) != 1)
    return std::unexpected(error::bad_revision);
  if (h.header_size < 92 || h.header_size > s.size())
    return std::unexpected(error::bad_size);
  // The CRC over header_size bytes with its own field zeroed.
  std::uint32_t c = crc32_update(crc32_init, s.first(16));
  constexpr std::byte zero[4]{};
  c = crc32_update(c, zero);
  c = crc32_final(crc32_update(c, s.subspan(20, h.header_size - 20)));
  if (c != load_le32(s.data() + 16))
    return std::unexpected(error::bad_crc);
  h.my_lba = load_le64(s.data() + 24);
  h.alternate_lba = load_le64(s.data() + 32);
  h.first_usable = load_le64(s.data() + 40);
  h.last_usable = load_le64(s.data() + 48);
  for (int i = 0; i < 16; ++i)
    h.disk_guid.bytes[i] = std::to_integer<std::uint8_t>(s[56 + i]);
  h.entries_lba = load_le64(s.data() + 72);
  h.entry_count = load_le32(s.data() + 80);
  h.entry_size = load_le32(s.data() + 84);
  h.entries_crc = load_le32(s.data() + 88);
  if (h.my_lba != lba || h.alternate_lba >= disk_blocks || h.alternate_lba == lba ||
      h.first_usable > h.last_usable || h.last_usable >= disk_blocks || h.first_usable < 2)
    return std::unexpected(error::bad_lba);
  // Neither header lies in the usable range, so no partition can cover one.
  if (detail::overlap(h.first_usable, h.last_usable - h.first_usable + 1, h.my_lba, 1) ||
      detail::overlap(h.first_usable, h.last_usable - h.first_usable + 1, h.alternate_lba, 1))
    return std::unexpected(error::bad_lba);
  if (h.entry_size < 128 || (h.entry_size & (h.entry_size - 1)) || h.entry_count == 0 ||
      h.entry_bytes() > max_entry_bytes)
    return std::unexpected(error::bad_size);
  return h;
}

struct gpt_entry {
  guid type{}, unique{};
  std::uint64_t first = 0, last = 0, attributes = 0;
  std::array<char16_t, 36> name{}; // UTF-16LE, NUL-padded
  [[nodiscard]] constexpr bool used() const noexcept { return !type.is_zero(); }
};
constexpr gpt_entry parse_gpt_entry(std::span<const std::byte> s) noexcept {
  gpt_entry e;
  for (int i = 0; i < 16; ++i) {
    e.type.bytes[i] = std::to_integer<std::uint8_t>(s[i]);
    e.unique.bytes[i] = std::to_integer<std::uint8_t>(s[16 + i]);
  }
  e.first = load_le64(s.data() + 32);
  e.last = load_le64(s.data() + 40);
  e.attributes = load_le64(s.data() + 48);
  for (int i = 0; i < 36; ++i)
    e.name[i] = static_cast<char16_t>(load_le16(s.data() + 56 + 2 * i));
  return e;
}

// --- the table -------------------------------------------------------------------------------
enum class kind : std::uint8_t { none, mbr, gpt };

struct partition_info {
  std::uint64_t first = 0, count = 0; // LBA and length in blocks
  std::uint8_t mbr_type = 0;          // MBR: the type byte; GPT: 0
  bool bootable = false;              // MBR: status 0x80
  bool logical = false;               // MBR: inside the extended partition
  guid type{}, unique{};              // GPT
  std::uint64_t attributes = 0;       // GPT
  std::array<char16_t, 36> name{};    // GPT
};

template <std::size_t MaxPartitions = 16>
struct table {
  kind k = kind::none;
  std::array<partition_info, MaxPartitions> parts{};
  std::size_t count = 0;
  std::size_t dropped = 0; // valid partitions past MaxPartitions
  // GPT: which headers (with their entry arrays) were valid; the primary is used when it
  // is, else the backup.
  bool primary_ok = false, backup_ok = false;
  guid disk_guid{};
  std::uint32_t disk_signature = 0; // MBR
  [[nodiscard]] std::span<const partition_info> partitions() const noexcept {
    return {parts.data(), count};
  }
};

inline constexpr unsigned max_logical = 64;

namespace detail {
// Reads one block into the scratch lease (emptied first), the lease coming back either way.
template <io::block_device D>
task<io::result<std::span<const std::byte>>> read_block(D& d, vtr::lease& scratch,
                                                        std::uint64_t lba) {
  scratch.clear();
  auto c = co_await d.read_blocks(lba, 1, std::move(scratch));
  scratch = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  co_return std::span<const std::byte>(scratch.bytes());
}

struct gpt_found {
  gpt_header h;
  bool ok = false;
};

// One header and its entry array, checked; entries go to `t` when `keep`.
template <std::size_t N, io::block_device D>
task<std::expected<gpt_header, error>> read_gpt(D& d, vtr::lease& scratch, std::uint64_t lba,
                                                table<N>& t, bool keep) {
  const io::block_geometry g = d.geometry();
  auto b = co_await read_block(d, scratch, lba);
  if (!b)
    co_return std::unexpected(error::io);
  auto h = parse_gpt_header(*b, lba, g.block_count);
  if (!h)
    co_return std::unexpected(h.error());
  // The entry array lies outside the usable range and inside the disk.
  const std::uint64_t array_blocks = (h->entry_bytes() + g.block_size - 1) / g.block_size;
  if (h->entries_lba < 2 || h->entries_lba >= g.block_count ||
      array_blocks > g.block_count - h->entries_lba ||
      overlap(h->entries_lba, array_blocks, h->first_usable,
              h->last_usable - h->first_usable + 1) ||
      overlap(h->entries_lba, array_blocks, lba, 1))
    co_return std::unexpected(error::bad_lba);
  std::uint32_t crc = crc32_init;
  std::uint64_t left = h->entry_bytes();
  std::size_t kept = 0, dropped = 0;
  std::array<std::uint64_t, 2> spans[N]{}; // [first, last] of kept entries, for overlaps
  // Overlap checks beyond the kept entries would need unbounded memory: entries past N
  // are checked against the kept ones only (README: known limit).
  for (std::uint64_t k = 0; k < array_blocks; ++k) {
    auto blk = co_await read_block(d, scratch, h->entries_lba + k);
    if (!blk)
      co_return std::unexpected(error::io);
    const std::size_t take = left < blk->size() ? static_cast<std::size_t>(left) : blk->size();
    crc = crc32_update(crc, blk->first(take));
    left -= take;
    for (std::size_t off = 0; off + h->entry_size <= take; off += h->entry_size) {
      const gpt_entry e = parse_gpt_entry(blk->subspan(off, 128));
      if (!e.used())
        continue;
      if (e.first > e.last || e.first < h->first_usable || e.last > h->last_usable)
        co_return std::unexpected(error::bad_entry);
      for (std::size_t j = 0; j < kept; ++j)
        if (overlap(e.first, e.last - e.first + 1, spans[j][0], spans[j][1] - spans[j][0] + 1))
          co_return std::unexpected(error::bad_entry);
      if (kept == N) {
        ++dropped;
        continue;
      }
      spans[kept] = {e.first, e.last};
      if (keep) {
        partition_info& p = t.parts[kept];
        p = {};
        p.first = e.first;
        p.count = e.last - e.first + 1;
        p.type = e.type;
        p.unique = e.unique;
        p.attributes = e.attributes;
        p.name = e.name;
      }
      ++kept;
    }
    // An entry size above the block size: entries straddle blocks. Only 128-byte
    // multiples up to the block size are parsed (README); larger ones still count in
    // the CRC and the table is refused below.
  }
  if (crc32_final(crc) != h->entries_crc)
    co_return std::unexpected(error::bad_crc);
  if (h->entry_size > g.block_size)
    co_return std::unexpected(error::bad_size);
  if (keep) {
    t.count = kept;
    t.dropped = dropped;
  }
  co_return *h;
}

template <std::size_t N, io::block_device D>
task<std::expected<void, error>> read_logical(D& d, vtr::lease& scratch, const mbr_entry& ext,
                                              table<N>& t) {
  std::uint64_t ebr = ext.first;
  const std::uint64_t end = std::uint64_t{ext.first} + ext.count;
  for (unsigned links = 0;; ++links) {
    if (links == max_logical)
      co_return std::unexpected(error::loop);
    auto b = co_await read_block(d, scratch, ebr);
    if (!b)
      co_return std::unexpected(error::io);
    if (b->size() < 512 || (*b)[510] != std::byte{0x55} || (*b)[511] != std::byte{0xaa})
      co_return std::unexpected(error::no_signature);
    const mbr_entry part = entry_at(*b, mbr_entry_offset);
    const mbr_entry next = entry_at(*b, mbr_entry_offset + 16);
    if (part.used()) {
      // The logical partition is relative to its EBR, and lies after it, inside the
      // extended partition.
      const std::uint64_t first = ebr + part.first;
      if (part.first == 0 || first + part.count > end || (part.status != 0 && part.status != 0x80))
        co_return std::unexpected(error::bad_entry);
      for (std::size_t j = 0; j < t.count; ++j)
        if (overlap(first, part.count, t.parts[j].first, t.parts[j].count))
          co_return std::unexpected(error::bad_entry);
      if (t.count < N) {
        partition_info& p = t.parts[t.count++];
        p = {};
        p.first = first;
        p.count = part.count;
        p.mbr_type = part.type;
        p.bootable = part.status == 0x80;
        p.logical = true;
      } else {
        ++t.dropped;
      }
    }
    if (!next.used())
      co_return std::expected<void, error>{};
    // The next EBR is relative to the extended partition's start, inside it, after this
    // one (so the chain only moves forward and cannot loop).
    // It also lies past this link's logical partition: with the EBRs in order, no logical
    // partition then covers an EBR (a file system written there would rewrite the chain).
    const std::uint64_t at = std::uint64_t{ext.first} + next.first;
    if (!next.extended() || at <= ebr || at >= end ||
        (part.used() && at < ebr + part.first + part.count))
      co_return std::unexpected(error::bad_entry);
    ebr = at;
  }
}
} // namespace detail

// Reads the partition table of `d` (see the top of this file). `scratch`: a lease whose
// capacity holds at least one block (it comes back through the reference, emptied).
template <std::size_t MaxPartitions = 16, io::block_device D>
task<std::expected<table<MaxPartitions>, error>> read_table(D& d, vtr::lease& scratch) {
  table<MaxPartitions> t;
  const io::block_geometry g = d.geometry();
  auto b0 = co_await detail::read_block(d, scratch, 0);
  if (!b0)
    co_return std::unexpected(error::io);
  auto m = parse_mbr(*b0, g.block_count);
  if (!m) {
    // Unpartitioned: no signature, or a volume boot record whose boot code fills the
    // entries (a file system at LBA 0).
    if (m.error() == error::no_signature ||
        (m.error() == error::bad_entry && is_volume_boot_record(*b0)))
      co_return t;
    co_return std::unexpected(m.error());
  }
  if (!m->protective()) {
    t.disk_signature = m->disk_signature;
    if (m->empty())
      co_return t;
    t.k = kind::mbr;
    for (const mbr_entry& e : m->entries) {
      if (!e.used() || e.extended())
        continue;
      if (t.count < MaxPartitions) {
        partition_info& p = t.parts[t.count++];
        p.first = e.first;
        p.count = e.count;
        p.mbr_type = e.type;
        p.bootable = e.status == 0x80;
      } else {
        ++t.dropped;
      }
    }
    for (const mbr_entry& e : m->entries)
      if (e.used() && e.extended())
        if (auto r = co_await detail::read_logical(d, scratch, e, t); !r)
          co_return std::unexpected(r.error());
    co_return t;
  }
  t.k = kind::gpt;
  auto primary = co_await detail::read_gpt(d, scratch, 1, t, true);
  t.primary_ok = primary.has_value();
  // The backup: where the primary says, or the last block.
  const std::uint64_t backup_lba = primary ? primary->alternate_lba : g.block_count - 1;
  auto backup = co_await detail::read_gpt(d, scratch, backup_lba, t, !primary);
  t.backup_ok = backup.has_value() && backup->alternate_lba == 1 &&
                (!primary || (backup->disk_guid == primary->disk_guid &&
                              backup->first_usable == primary->first_usable &&
                              backup->last_usable == primary->last_usable));
  if (!t.primary_ok && !t.backup_ok)
    co_return std::unexpected(primary.error());
  t.disk_guid = primary ? primary->disk_guid : backup->disk_guid;
  co_return t;
}

} // namespace vtr::partition
